#include "rk_mpp_decoder.h"
#include <chrono>
#include <cstring>

namespace
{

// decode_put_packet 抢不到输入 task 时的重试上界（见 SendPacket 里的长注释）。
// 1080p30 一帧 ≈ 33ms，4 个输入 task 时最长等待≈1 帧周期，200ms 留足余量。
const int kPutRetryMs = 200;

// 把一帧解码输出（NV12，可能带对齐 padding）拷进一个**自有内存**的 FrameBuffer 再回调。
//
// 为什么必须这么写（原实现三个真 bug，全都被"没人调用"掩盖了）：
//   1) `FrameBuffer fb{}; memcpy(fb.data, buf_ptr, total_size);`
//      —— fb.data 是 `uint8_t*[3]`，fb{} 后三个元素都是 nullptr，往 fb.data 写
//      等于往「数组自身地址」写 → 立即段错误 / 踩栈。
//   2) 就算改成 fb.data[0]，fb 也没有分配内存、data[1] 是空指针；而且源是
//      hor_stride × ver_stride（对齐后），与本帧宽高不等 → 必须逐行按 stride 拷。
//   3) FrameBuffer 是 RAII（析构 Release）：栈上对象在回调期间有效，回调返回后
//      自动归还，回调方 **不能** 把指针存起来跨帧用 —— 与 pipeline 里"池块视图"
//      的约定一致（要留就自己拷）。
bool EmitDecoded(MppFrame frame, DecodeFrameCallback cb, void *arg)
{
    const int w = static_cast<int>(mpp_frame_get_width(frame));
    const int h = static_cast<int>(mpp_frame_get_height(frame));
    const int hor_stride = static_cast<int>(mpp_frame_get_hor_stride(frame));
    const int ver_stride = static_cast<int>(mpp_frame_get_ver_stride(frame));
    if (w <= 0 || h <= 0 || hor_stride < w || ver_stride < h)
    {
        mpp_err("drop frame: bad geometry %dx%d stride %dx%d\n", w, h, hor_stride,
                ver_stride);
        return false;
    }

    MppBuffer buf = mpp_frame_get_buffer(frame);
    if (!buf)
    {
        mpp_err("drop frame: no buffer\n");
        return false;
    }
    // 上面 open() 已强制 MPP_DEC_SET_OUTPUT_FORMAT = MPP_FMT_YUV420SP（关 FBC），
    // 所以这里拿到的是可直接读的 NV12 指针；开了 FBC 就只能读压缩数据。
    const uint8_t *src = static_cast<const uint8_t *>(mpp_buffer_get_ptr(buf));
    if (!src)
    {
        mpp_err("drop frame: null buffer ptr\n");
        return false;
    }

    FrameBuffer out;
    if (!out.Allocate(w, h, PixelFormat::FMT_NV12))
    {
        mpp_err("drop frame: FrameBuffer::Allocate(%dx%d) fail\n", w, h);
        return false;
    }
    const size_t dst_stride = static_cast<size_t>(out.stride[0]);
    for (int r = 0; r < h; ++r)
    {
        std::memcpy(out.data[0] + static_cast<size_t>(r) * dst_stride,
                    src + static_cast<size_t>(r) * hor_stride, static_cast<size_t>(w));
    }
    // NV12：UV 平面紧跟 Y 之后，Y 区总长 = hor_stride * ver_stride
    const uint8_t *uv = src + static_cast<size_t>(hor_stride) * ver_stride;
    for (int r = 0; r < h / 2; ++r)
    {
        std::memcpy(out.data[1] + static_cast<size_t>(r) * dst_stride,
                    uv + static_cast<size_t>(r) * hor_stride, static_cast<size_t>(w));
    }
    out.data_size = dst_stride * static_cast<size_t>(h) * 3 / 2;

    if (cb)
        cb(out, arg);
    return true;
}

} // namespace

MppDecoder::MppDecoder() = default;
MppDecoder::~MppDecoder()
{
    close();
}

bool MppDecoder::open(bool is_h265)
{
    if(m_opened) return false;
    MPP_RET ret = mpp_create(&m_mpp_ctx, &m_mpp_api);
    if (ret != MPP_OK)
    {
        mpp_err("mpp_create fail ret:%d\n", ret);
        m_mpp_ctx = nullptr;
        m_mpp_api = nullptr;
        return false;
    }

    // ★ mpp_init 是必须的第一步：原实现漏了它（且 m_mpp_ctx 被误声明成 MppCtx*），
    //   之后所有 control / put_packet 都作用在未初始化的 ctx 上 —— 这条解码路径
    //   从写下来那天起就没跑通过，只是**没有任何调用方**所以一直没暴露。
    //   注意 mpp_init 是**自由函数**（不是 MppApi 的成员），见 rockchip/rk_mpi.h。
    ret = mpp_init(m_mpp_ctx, MPP_CTX_DEC,
                   is_h265 ? MPP_VIDEO_CodingHEVC : MPP_VIDEO_CodingAVC);
    if (ret != MPP_OK)
    {
        mpp_err("mpp_init(dec) fail ret:%d\n", ret);
        close();
        return false;
    }

    // 解码器配置：开启自动帧分割，裸流必备
    MppDecCfg cfg = nullptr;
    mpp_dec_cfg_init(&cfg);
    ret = m_mpp_api->control(m_mpp_ctx, MPP_DEC_GET_CFG, cfg);
    if (ret == MPP_OK)
    {
        // base:split_parse = 1 自动分割H265裸流
        mpp_dec_cfg_set_u32(cfg, "base:split_parse", 1);
        m_mpp_api->control(m_mpp_ctx, MPP_DEC_SET_CFG, cfg);
    }
    mpp_dec_cfg_deinit(cfg);

    // 【重要】强制关闭FBC压缩输出，输出原生NV12，防止拿到压缩图像
    MppFrameFormat out_fmt = MPP_FMT_YUV420SP;
    m_mpp_api->control(m_mpp_ctx, MPP_DEC_SET_OUTPUT_FORMAT, &out_fmt);

    m_opened = true;
    // 别再把编码格式写死成 HEVC：T14 走的是 H.264，日志误导排查方向
    mpp_log("MppDecoder open success, %s\n", is_h265 ? "HEVC" : "H264");
    return true;
}

// 把一包码流塞进 MPP（原始实现整体搬进来；只是抽出来给「参数集 + 首包」拼接复用）。
//
// ★ 为什么必须有重试（2026-12-07 修的第二个真 bug，T14 逐包喂才暴露）：
//   `mpp_init(MPP_CTX_DEC)` 把 mInputTimeout 设成 MPP_POLL_NON_BLOCK，输入 port 只有
//   mInputTaskCount = 4 个 task（mpp.c: mpp_init → `mInputTaskCount = 4;`
//   `mInputTimeout = MPP_POLL_NON_BLOCK`）。`mpp_put_packet` 抢不到 task 时
//   `mpp_poll(..., MPP_POLL_NON_BLOCK)` 立刻失败 → 返回 **MPP_ERR_BUFFER_FULL(-1012)**
//   （mpp.c: `ret = MPP_ERR_BUFFER_FULL;`）。也就是说：**BUFFER_FULL 不是错误，
//   而是「解码线程还没吃掉上一包」的暂时性背压**。
//   原实现把它当致命错误 `return false`，上层除了丢这包别无选择 —— T14 连喂 40 包
//   时只有前 4~5 包进得去（日志里 `decode_put_packet ret:-1012` 刷屏），IDR 之后的
//   P 帧全丢，帧数自然是 0。官方 mpi_dec_test 的写法就是
//   `do { ret = decode_put_packet(ctx, pkt); } while (ret == MPP_ERR_BUFFER_FULL)`。
//   这里给**有界**重试：每轮顺手把已就绪的帧取走（否则输出侧 mFrmOut 会一直涨），
//   超过 kPutRetryMs 才认输（真卡死时仍然返回 false，不把调用方永久挂住）。
//
// 包体生命周期：`mpp_packet_init()` 初始化的是「无 buffer 的包」，mpp_put_packet 会走
// copy 路径（`mpp_packet_copy_init` 把数据拷进内部 pool，mpp.c），所以 put 成功后立刻
// `mpp_packet_deinit()`、调用方的 vector 下一行析构都是安全的。
bool MppDecoder::SendPacket(const uint8_t* data, size_t len)
{
    if (!data || len == 0)
        return false;

    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(kPutRetryMs);
    while (true)
    {
        MppPacket pkt = nullptr;
        // 初始化packet，装入裸码流
        MPP_RET ret = mpp_packet_init(&pkt, const_cast<uint8_t*>(data), len);
        if (ret != MPP_OK)
        {
            mpp_err("mpp_packet_init fail\n");
            return false;
        }

        // 送入码流包（重试时必须重新 init：上一轮的包已经被 MPP 消费/释放）
        ret = m_mpp_api->decode_put_packet(m_mpp_ctx, pkt);
        mpp_packet_deinit(&pkt); // 送完即可释放packet（包体已被 MPP 拷走）

        if (ret == MPP_OK)
            return true;
        if (ret != MPP_ERR_BUFFER_FULL)
        {
            mpp_err("decode_put_packet ret:%d\n", ret);
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            mpp_err("decode_put_packet: input queue full for >%d ms, drop %zu bytes\n",
                    kPutRetryMs, len);
            return false;
        }
        // 背压期间顺手取走已就绪的帧：既让输出侧不堆积，也让上层更早拿到画面
        DrainFrames(0);
        usleep(1000);
    }
}

// 参数集预热：只在**第一次** decode 时把 m_extradata 拼在包前送进去。
// 为什么这样做：mp4 的 AVCC 流经 h264_mp4toannexb 后首包一般已内联 SPS/PPS，
// 但不保证（切段 / 半路接入）；显式喂一次是幂等的，代价只有一次几十字节拷贝。
bool MppDecoder::set_extradata(const uint8_t* data, size_t len)
{
    if (!data || len == 0)
        return false;
    m_extradata.assign(data, data + len);
    m_extradata_fed = false;
    return true;
}

bool MppDecoder::decode(const uint8_t* data, size_t len)
{
    if (!m_opened || !m_mpp_ctx || !m_mpp_api)
        return false;
    if (!data || len == 0)
        return false;

    if (!m_extradata.empty() && !m_extradata_fed)
    {
        std::vector<uint8_t> joined;
        joined.reserve(m_extradata.size() + len);
        joined.insert(joined.end(), m_extradata.begin(), m_extradata.end());
        joined.insert(joined.end(), data, data + len);
        m_extradata_fed = true; // 只喂一次：解析器自己会记住参数集
        if (!SendPacket(joined.data(), joined.size()))
            return false;
    }
    else if (!SendPacket(data, len))
    {
        return false;
    }

    // 把已经出来的帧取走（异步：put 成功≠立刻有帧，所以给一个有界等待）
    DrainFrames(50);
    return true;
}

// MPP 解码异步：put_packet 之后帧要过一会儿才出。这里轮询到「暂时没帧 / 超时」为止。
// ★ 必须有上界：原实现是 `while (ret == MPP_OK)` + timeout 时 continue，
//   一旦（例如只送了半帧、或格式不匹配）永远没有帧，线程就在这里每 1ms 死转，
//   且没有任何退出条件 —— 又一处"没人调用才没炸"的隐患。
//
// ★ 第二个坑（2026-12-07 修，T14 逐包喂才暴露）：`wait_ms` 原来是**形同虚设**的。
//   MPP 解码器初始化时 `mOutputTimeout == MPP_POLL_NON_BLOCK`（mpp.c: mpp_init），
//   输出队列空时 `mpp_get_frame` **不阻塞**，直接 `*frame = NULL; return MPP_OK`
//   （mpp.c: mpp_get_frame 的 list 空分支）——注意返回的是 **MPP_OK**，不是
//   MPP_ERR_TIMEOUT。原实现在 `if (!frame) return;` 上第一次就退出，等于「一帧都不等」：
//   put 成功后帧还在解码器里，decode() 立刻返回，后续没人再来取 → 帧数永远是 0。
//   现在：**第一帧**允许等到 deadline（这是 wait_ms 的真实语义）；一旦取到过帧，
//   就继续非阻塞取到队列空为止立刻返回（否则每个「暂时没帧」的包都白等一个 wait_ms，
//   会把实时链路按 wait_ms/包 的速度拖慢）。
void MppDecoder::DrainFrames(int wait_ms)
{
    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);

    MppFrame frame = nullptr;
    bool got_any = false; // 本轮是否已经吐过帧（决定「没帧」时要不要继续等）
    while (true)
    {
        MPP_RET ret = m_mpp_api->decode_get_frame(m_mpp_ctx, &frame);
        if (ret != MPP_OK && ret != MPP_ERR_TIMEOUT)
        {
            mpp_err("decode_get_frame ret:%d\n", ret);
            return;
        }

        // 「没帧」有两种表现：MPP_ERR_TIMEOUT（设过阻塞超时）/
        // MPP_OK + frame == NULL（默认非阻塞，最常见）
        if (ret == MPP_ERR_TIMEOUT || !frame)
        {
            if (!got_any && std::chrono::steady_clock::now() < deadline)
            {
                usleep(1000);
                continue;
            }
            return;
        }

        // 分辨率变更 / 首帧：必须把新格式回灌并置 READY，否则后续帧全丢
        if (mpp_frame_get_info_change(frame))
        {
            MppFrameFormat out_fmt = MPP_FMT_YUV420SP;
            m_mpp_api->control(m_mpp_ctx, MPP_DEC_SET_OUTPUT_FORMAT, &out_fmt);
            mpp_frame_deinit(&frame);
            if (m_mpp_api->control(m_mpp_ctx, MPP_DEC_SET_INFO_CHANGE_READY, nullptr) !=
                MPP_OK)
            {
                mpp_err("MPP_DEC_SET_INFO_CHANGE_READY fail\n");
                return;
            }
            continue;
        }

        EmitDecoded(frame, m_cb, m_user_arg);
        mpp_frame_deinit(&frame);
        frame = nullptr; // mpp_frame_deinit 之后指针悬空，必须清掉再进下一轮
        got_any = true;  // 已经吐过帧 → 后面「没帧」就直接返回，不再等 deadline
    }
}

void MppDecoder::set_decode_callback(DecodeFrameCallback cb, void* user_arg)
{
    m_cb = std::move(cb);
    m_user_arg = user_arg;
}

void MppDecoder::close()
{
    if(m_mpp_ctx)
    {
        mpp_destroy(m_mpp_ctx);
        m_mpp_ctx = nullptr;
        m_mpp_api = nullptr;
    }
    m_cb = nullptr;
    m_user_arg = nullptr;
    // 参数集缓存跟着解码器一起清：close() 之后重新 open 必须能接受新的参数集
    m_extradata.clear();
    m_extradata_fed = false;
    m_opened = false;
}

bool MppDecoder::is_opened() const
{
    return m_opened;
}

// ---------------------------------------------------------------------------
// 平台层解码器工厂（声明在 decoder_interface.h，signature 是历史命名 create_decoder()）。
// 之前**只有声明没有实现** → 任何调用都会链接失败；同时 MppDecoder 虽然编进了
// libdecoder.so，却没有任何调用方，等于一条从未执行过的死代码路径（本轮修了其中
// 三个真 bug，并用 scripts/tests/t13_adapters.cpp 的编→解回环把它跑起来）。
// ---------------------------------------------------------------------------
std::unique_ptr<DecoderInterface> create_decoder()
{
    return std::unique_ptr<DecoderInterface>(new MppDecoder());
}
