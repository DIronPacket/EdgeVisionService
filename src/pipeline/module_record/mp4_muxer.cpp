#include "mp4_muxer.h"

// install/<平台>/include 下的 FFmpeg 头是 C 头（没有 extern "C" 包裹），
// C++ 里必须自己包一层，否则符号会按 C++ 规则 mangle 成 _Z...avformat_*，
// 链接时与 libav*.so 里的 C 符号对不上（HANDOFF §2.3 的既有写法，
// 同 src/platform/{capture,decoder,encoder}）。
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mathematics.h>
}

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{

struct NalRef
{
  const uint8_t *data;
  size_t len;
};

// 扫 Annex-B 起始码，切出每个 NAL（不含起始码）。
// 4 字节起始码 00 00 00 01 会在 i+1 处命中，前一个 NAL 末尾会多留一个 0，这里吃掉。
void SplitAnnexB(const uint8_t *buf, size_t len, std::vector<NalRef> &out)
{
  out.clear();
  if (!buf || len < 4)
    return;
  size_t i = 0;
  while (i + 3 <= len)
  {
    if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 1)
    {
      const size_t nal = i + 3;
      size_t j = nal;
      while (j + 3 <= len)
      {
        if (buf[j] == 0 && buf[j + 1] == 0 && buf[j + 2] == 1)
          break;
        ++j;
      }
      size_t nal_end = (j + 3 <= len) ? j : len;
      if (nal_end > nal && buf[nal_end - 1] == 0)
        --nal_end;
      if (nal_end > nal)
      {
        NalRef r;
        r.data = buf + nal;
        r.len = nal_end - nal;
        out.push_back(r);
      }
      i = (j + 3 <= len) ? j : len;
    }
    else
    {
      ++i;
    }
  }
}

int NalType(const NalRef &nal, CodingType codec)
{
  if (nal.len == 0)
    return -1;
  if (codec == VIDEO_CodingH264)
    return nal.data[0] & 0x1F;
  return (nal.data[0] >> 1) & 0x3F;
}

void PutU16(std::vector<uint8_t> &v, size_t x)
{
  v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
  v.push_back(static_cast<uint8_t>(x & 0xFF));
}

void PutU32(std::vector<uint8_t> &v, size_t x)
{
  v.push_back(static_cast<uint8_t>((x >> 24) & 0xFF));
  v.push_back(static_cast<uint8_t>((x >> 16) & 0xFF));
  v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
  v.push_back(static_cast<uint8_t>(x & 0xFF));
}

// avcC（ISO/IEC 14496-15 §5.2.4.1）。SPS/PPS 带 NAL 头一个字节。
bool BuildAvcC(const std::vector<uint8_t> &sps, const std::vector<uint8_t> &pps,
               std::vector<uint8_t> &out)
{
  if (sps.size() < 4 || pps.empty())
    return false;
  out.push_back(1);       // configurationVersion
  out.push_back(sps[1]);  // AVCProfileIndication
  out.push_back(sps[2]);  // profile_compatibility
  out.push_back(sps[3]);  // AVCLevelIndication
  out.push_back(0xFF);    // 6 bits reserved | lengthSizeMinusOne = 3（4 字节长度）
  out.push_back(0xE1);    // 3 bits reserved | numOfSequenceParameterSets = 1
  PutU16(out, sps.size());
  out.insert(out.end(), sps.begin(), sps.end());
  out.push_back(1);       // numOfPictureParameterSets = 1
  PutU16(out, pps.size());
  out.insert(out.end(), pps.begin(), pps.end());
  return true;
}

// hvcC（ISO/IEC 14496-15 §8.3.3.1）。
// profile_tier_level 在 SPS 里是字节对齐的（NAL 头 2 字节之后）：
//   sps[2] = profile_space|tier|profile_idc，sps[3..6] = compat，sps[7..12] = constraint，
//   sps[13] = level_idc。chromaFormat / bitDepth 按本工程固定 4:2:0 / 8bit 填。
bool BuildHvcC(const std::vector<uint8_t> &vps, const std::vector<uint8_t> &sps,
               const std::vector<uint8_t> &pps, std::vector<uint8_t> &out)
{
  if (vps.empty() || sps.size() < 14 || pps.empty())
    return false;
  out.push_back(1);       // configurationVersion
  out.push_back(sps[2]);  // general_profile_space | tier | profile_idc
  for (int k = 3; k <= 6; ++k)
    out.push_back(sps[k]); // general_profile_compatibility_flags
  for (int k = 7; k <= 12; ++k)
    out.push_back(sps[k]); // general_constraint_indicator_flags
  out.push_back(sps[13]);  // general_level_idc
  out.push_back(0xF0);     // min_spatial_segmentation_idc 高 4 位保留
  out.push_back(0x00);
  out.push_back(0xFC);     // parallelismType = 0
  out.push_back(0xFD);     // chromaFormat = 1（4:2:0）
  out.push_back(0xF8);     // bitDepthLumaMinus8 = 0
  out.push_back(0xF8);     // bitDepthChromaMinus8 = 0
  out.push_back(0x00);     // avgFrameRate
  out.push_back(0x00);
  out.push_back(0x0F);     // numTemporalLayers=1, temporalIdNested=1, lengthSizeMinusOne=3
  out.push_back(3);        // numOfArrays：VPS / SPS / PPS

  const std::vector<uint8_t> *arrays[3] = {&vps, &sps, &pps};
  const uint8_t types[3] = {32, 33, 34};
  for (int a = 0; a < 3; ++a)
  {
    out.push_back(static_cast<uint8_t>(0x80 | types[a])); // array_completeness=1
    PutU16(out, 1);                                       // numNalus
    PutU16(out, arrays[a]->size());
    out.insert(out.end(), arrays[a]->begin(), arrays[a]->end());
  }
  return true;
}

bool FsyncAndRename(const std::string &tmp, const std::string &dst)
{
  int fd = ::open(tmp.c_str(), O_RDONLY);
  if (fd >= 0)
  {
    ::fsync(fd);
    ::close(fd);
  }
  if (::rename(tmp.c_str(), dst.c_str()) != 0)
  {
    std::fprintf(stderr, "[Mp4Muxer] rename %s -> %s 失败: %s\n", tmp.c_str(),
                 dst.c_str(), std::strerror(errno));
    return false;
  }
  // 目录项也要落盘，否则掉电后可能看不到新文件
  std::string dir = dst;
  const size_t slash = dir.find_last_of('/');
  dir = (slash == std::string::npos) ? std::string(".") : dir.substr(0, slash);
  if (dir.empty())
    dir = "/";
  int dfd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  if (dfd >= 0)
  {
    ::fsync(dfd);
    ::close(dfd);
  }
  return true;
}

} // namespace

struct Mp4Muxer::Impl
{
  AVFormatContext *fmt = nullptr;
  AVStream *st = nullptr;
  AVPacket *pkt = nullptr;
  std::string tmp_path;
  int64_t base_pts_us = -1;
  int64_t last_dts = -1;
  uint64_t bytes_written = 0;

  ~Impl() { Release(); }

  void Release()
  {
    if (pkt)
      av_packet_free(&pkt);
    if (fmt)
    {
      if (fmt->pb)
        avio_closep(&fmt->pb);
      avformat_free_context(fmt);
      fmt = nullptr;
    }
    st = nullptr;
    base_pts_us = -1;
    last_dts = -1;
  }
};

Mp4Muxer::Mp4Muxer() : impl_(new Impl()) {}

Mp4Muxer::~Mp4Muxer()
{
  if (impl_)
  {
    abort_and_remove();
    delete impl_;
    impl_ = nullptr;
  }
}

void Mp4Muxer::CollectParamSets(const EncodedPacket &pkt,
                                std::vector<uint8_t> &vps,
                                std::vector<uint8_t> &sps,
                                std::vector<uint8_t> &pps)
{
  std::vector<NalRef> nals;
  SplitAnnexB(pkt.data.data(), pkt.data.size(), nals);
  for (size_t i = 0; i < nals.size(); ++i)
  {
    const int t = NalType(nals[i], pkt.codec);
    std::vector<uint8_t> *dst = NULL;
    if (pkt.codec == VIDEO_CodingH264)
    {
      if (t == 7)
        dst = &sps;
      else if (t == 8)
        dst = &pps;
    }
    else
    {
      if (t == 32)
        dst = &vps;
      else if (t == 33)
        dst = &sps;
      else if (t == 34)
        dst = &pps;
    }
    // 先到先得：同一会话内参数集不变，后续 IDR 重复携带的不用覆盖
    if (dst && dst->empty())
      dst->assign(nals[i].data, nals[i].data + nals[i].len);
  }
}

bool Mp4Muxer::open(const std::string &tmp_path, CodingType codec, int width,
                    int height, int fps, const std::vector<uint8_t> &vps,
                    const std::vector<uint8_t> &sps,
                    const std::vector<uint8_t> &pps)
{
  if (!impl_ || impl_->fmt || width <= 0 || height <= 0)
    return false;

  std::vector<uint8_t> extradata;
  const bool ok = (codec == VIDEO_CodingH264)
                      ? BuildAvcC(sps, pps, extradata)
                      : BuildHvcC(vps, sps, pps, extradata);
  if (!ok)
  {
    std::fprintf(stderr,
                 "[Mp4Muxer] 参数集不完整（%s），无法生成 MP4 extradata: %s\n",
                 codec == VIDEO_CodingH264 ? "h264 需要 SPS+PPS"
                                           : "h265 需要 VPS+SPS+PPS",
                 tmp_path.c_str());
    return false;
  }

  AVFormatContext *fmt = nullptr;
  if (avformat_alloc_output_context2(&fmt, NULL, "mp4", tmp_path.c_str()) < 0 ||
      !fmt)
    return false;

  AVStream *st = avformat_new_stream(fmt, NULL);
  if (!st)
  {
    avformat_free_context(fmt);
    return false;
  }
  st->time_base = AVRational{1, 90000};
  st->avg_frame_rate = AVRational{fps > 0 ? fps : 30, 1};
  st->r_frame_rate = st->avg_frame_rate;
  st->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
  st->codecpar->codec_id =
      (codec == VIDEO_CodingH264) ? AV_CODEC_ID_H264 : AV_CODEC_ID_HEVC;
  st->codecpar->width = width;
  st->codecpar->height = height;
  st->codecpar->format = AV_PIX_FMT_YUV420P;
  st->codecpar->extradata = static_cast<uint8_t *>(
      av_mallocz(extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
  if (!st->codecpar->extradata)
  {
    avformat_free_context(fmt);
    return false;
  }
  std::memcpy(st->codecpar->extradata, extradata.data(), extradata.size());
  st->codecpar->extradata_size = static_cast<int>(extradata.size());

  // fMP4：每个关键帧一个分片 + 空 moov，掉电最多丢当前分片
  AVDictionary *opts = NULL;
  av_dict_set(&opts, "movflags", "frag_keyframe+empty_moov+default_base_moof",
              0);
  int ret = avio_open(&fmt->pb, tmp_path.c_str(), AVIO_FLAG_WRITE);
  if (ret < 0)
  {
    std::fprintf(stderr, "[Mp4Muxer] avio_open 失败: %s\n", tmp_path.c_str());
    av_dict_free(&opts);
    avformat_free_context(fmt);
    return false;
  }
  ret = avformat_write_header(fmt, &opts);
  av_dict_free(&opts);
  if (ret < 0)
  {
    std::fprintf(stderr, "[Mp4Muxer] avformat_write_header 失败: %d\n", ret);
    avio_closep(&fmt->pb);
    avformat_free_context(fmt);
    return false;
  }

  impl_->fmt = fmt;
  impl_->st = st;
  impl_->pkt = av_packet_alloc();
  impl_->tmp_path = tmp_path;
  impl_->base_pts_us = -1;
  impl_->last_dts = -1;
  impl_->bytes_written = 0;
  if (!impl_->pkt)
  {
    impl_->Release();
    ::unlink(tmp_path.c_str());
    return false;
  }
  return true;
}

bool Mp4Muxer::write(const EncodedPacket &pkt)
{
  if (!impl_ || !impl_->fmt || !impl_->st || !impl_->pkt)
    return false;

  std::vector<NalRef> nals;
  SplitAnnexB(pkt.data.data(), pkt.data.size(), nals);
  if (nals.empty())
    return false;

  // MP4 用 4 字节长度前缀；参数集已进 extradata，AUD 对封装无意义，都丢掉
  std::vector<uint8_t> payload;
  payload.reserve(pkt.data.size());
  for (size_t i = 0; i < nals.size(); ++i)
  {
    const int t = NalType(nals[i], pkt.codec);
    if (pkt.codec == VIDEO_CodingH264)
    {
      if (t == 7 || t == 8 || t == 9)
        continue;
    }
    else
    {
      if (t == 32 || t == 33 || t == 34 || t == 35)
        continue;
    }
    PutU32(payload, nals[i].len);
    payload.insert(payload.end(), nals[i].data, nals[i].data + nals[i].len);
  }
  if (payload.empty())
    return false; // 例如只带参数集的包

  // 每段从 0 起算，避免片段之间时间戳跳变
  if (impl_->base_pts_us < 0)
    impl_->base_pts_us = static_cast<int64_t>(pkt.pts_us);
  int64_t rel_us = static_cast<int64_t>(pkt.pts_us) - impl_->base_pts_us;
  if (rel_us < 0)
    rel_us = 0;
  int64_t pts =
      av_rescale_q(rel_us, AVRational{1, 1000000}, impl_->st->time_base);
  if (pts <= impl_->last_dts)
    pts = impl_->last_dts + 1; // 采集时间戳可能重复/回退，DTS 必须严格递增
  impl_->last_dts = pts;

  if (av_new_packet(impl_->pkt, static_cast<int>(payload.size())) < 0)
    return false;
  std::memcpy(impl_->pkt->data, payload.data(), payload.size());
  impl_->pkt->pts = pts;
  impl_->pkt->dts = pts;
  impl_->pkt->stream_index = impl_->st->index;
  if (pkt.keyframe)
    impl_->pkt->flags |= AV_PKT_FLAG_KEY;

  const int ret = av_interleaved_write_frame(impl_->fmt, impl_->pkt);
  av_packet_unref(impl_->pkt);
  if (ret < 0)
    return false;
  impl_->bytes_written += payload.size();
  return true;
}

bool Mp4Muxer::close_and_commit(const std::string &final_path)
{
  if (!impl_ || !impl_->fmt)
    return false;
  const std::string tmp = impl_->tmp_path;
  const int ret = av_write_trailer(impl_->fmt);
  impl_->Release();
  if (ret < 0)
  {
    std::fprintf(stderr, "[Mp4Muxer] av_write_trailer 失败: %d（丢弃 %s）\n", ret,
                 tmp.c_str());
    ::unlink(tmp.c_str());
    return false;
  }
  return FsyncAndRename(tmp, final_path);
}

void Mp4Muxer::abort_and_remove()
{
  if (!impl_ || !impl_->fmt)
    return;
  const std::string tmp = impl_->tmp_path;
  av_write_trailer(impl_->fmt); // 尽力而为，失败也无所谓
  impl_->Release();
  if (!tmp.empty())
    ::unlink(tmp.c_str());
}

bool Mp4Muxer::is_open() const { return impl_ && impl_->fmt != nullptr; }

uint64_t Mp4Muxer::bytes_written() const
{
  return impl_ ? impl_->bytes_written : 0;
}



