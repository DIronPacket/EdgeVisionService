# src/common/crash —— 崩溃现场采集（`common_api`）

> 解决的问题：「程序死了但什么都没留下」。进程收到致命信号或 `std::terminate` 时，
> 先写一份**人类可读报告**，再把同一个信号按默认动作重新抛出，让内核按
> `/proc/sys/kernel/core_pattern` 落 core。
> **报告**回答"哪个程序、哪个函数"；**core + gdb** 回答"哪个变量"。
> 全链路（含抓不到 core 的排查）见 [docs/ops/CRASH_DUMP.md](../../../docs/ops/CRASH_DUMP.md)。

## 1. 构成

| 文件 | 行数 | 内容 |
| --- | --- | --- |
| `crash_handler.h` | 52 | `CrashConfig` / `InstallCrashHandler` / `UninstallCrashHandler` / `SetCrashTag` / `PrintBacktrace` |
| `crash_handler.cpp` | 501 | 信号安装、报告拼装与落盘、重抛、`terminate` 钩子 |

## 2. 行为

| 触发 | 处理 |
| --- | --- |
| `SIGSEGV` / `SIGBUS` / `SIGILL` / `SIGFPE` / `SIGABRT` | 写报告 → 重抛（`dump_core=true` 时交给内核落 core） |
| `SIGQUIT`（`trap_sigquit=true`） | 同上。**进程卡死时 `kill -QUIT <pid>` 就能拿到带业务上下文的现场** |
| `std::terminate`（`install_terminate=true`） | 写报告 → 打印 backtrace → 重抛 |

报告内容：程序名 / exe 路径 / pid / tid / 时间 / 信号名 / 故障地址 / 寄存器 / 调用栈 /
业务 tag（`SetCrashTag` 最多 8 条）。

**报告目录**按 `CrashConfig::report_dir` → 环境变量 `EVS_CRASH_DIR` → `./crash` 依次决定；
目录建不出来时退到 `/tmp`（崩在只读文件系统上也不至于连报告都没有）。

## 3. 实现要点（改这个文件前必读）

信号处理函数跑在**信号上下文**里，只能用 **async-signal-safe** 的调用：

1. 写文件只用 `open` / `write`（`WriteAll` / `WriteStr`），**不用** `fopen` / `printf` / `std::string` 拼接；
2. 调用栈用 `backtrace_symbols_fd`（内部也是 `write`），不用 `backtrace_symbols`（要 malloc）；
3. `strsignal()` 不在安全列表里 → 自己映射常用致命信号名；
4. 不能用 `localtime_r`（会读时区文件）→ 自己换算时间字段；
5. `backtrace()` **首次**调用会初始化 unwind 缓存（可能分配内存）→ `InstallCrashHandler()`
   里先做一次 warm-up 调用，把这次分配挪到非信号路径。

`SetCrashTag()` 有意**不加锁**（信号里读 tag 时不能等锁），因此建议只在启动 / 建链阶段写；
运行期高频改写可能读到半截值。

## 4. 用法

```cpp
// main 开头，必须早于任何线程创建
evs::common::CrashConfig cc;
cc.app_name = "evs_media";
cc.dump_core = true;
if (!evs::common::InstallCrashHandler(cc))
    std::fprintf(stderr, "[main] 崩溃 handler 未完全安装（继续运行）\n");

evs::common::SetCrashTag("config", cfg_path.c_str());   // 崩溃报告里会带上
```

三个进程（`evs_media` / `evs_comm` / `evs_upgrade`）都在 `main` 第一段调用它。
`evs_upgrade` 还会在每次阶段推进时 `SetCrashTag("upgrade_phase", …)` —— "设备停在半路"时
第一眼就能看到停在哪个阶段。

## 5. 已知限制

1. **`-rdynamic` 是前提**：可执行文件不导出动态符号表时，报告里只有 `+0x偏移`，没有函数名。
   三个进程的 `CMakeLists.txt` 都已加 `target_link_options(... PRIVATE -rdynamic)`。
2. 只 dump **触发信号的那个线程**的栈；多线程死锁/互踩仍需 gdb 对 core 做 `thread apply all bt`。
3. 报告里的地址要靠 `scripts/coredump/symbolize_report.sh` 转成 `函数/文件:行号`。
4. core 能不能落盘取决于 `ulimit -c`（systemd 下是 `LimitCORE`），**与 handler 无关**——
   handler 只负责"重抛同一个信号"。见 COMMANDS §12。
