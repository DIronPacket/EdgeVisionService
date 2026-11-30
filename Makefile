# ============================================================================
# EdgeVisionService · 顶层 Makefile（薄包装，不是第二套构建系统）
# ----------------------------------------------------------------------------
# 定位：CMake 的"短命令前端"。这里不列源文件、不写头文件依赖、不写编译规则，
#       真正的规则仍由 CMake 生成在 $(BUILD)/Makefile 里。
#       所以不存在"Makefile 与 CMakeLists 两套规则打架"的问题。
#
# 它替你省掉的重复劳动：
#   1. 首次构建自动 configure（含 compile_commands.json，供 VSCode / Cline 索引）
#   2. run / run-node 直接起程序，不依赖 $(BUILD)/run.sh（该脚本不入库，见 HANDOFF §1.5）
#   3. clean 只清编译产物，保留 $(BUILD)/ 下手写的 run.sh（盲目 rm -rf $(BUILD) 会把它删掉）
#
# 常用：
#   make                 # = cmake -S . -B $(BUILD) && cmake --build $(BUILD) -j$(nproc)
#   make media           # 只编媒体进程 evs_media
#   make comm            # 只编通信进程 evs_comm
#   make upgrade         # 只编升级进程 evs_upgrade
#   make proc PROC=media # 改「默认构建哪些进程」（all | media | comm | upgrade | 组合）
#   make run             # 起 EdgeVisionService（历史兼容壳，= 媒体进程逻辑）
#   make run-broker      # 起设备侧 MQTT 服务端（install/<平台>/sbin/mosquitto）
#   make run-media       # 起 evs_media（真实媒体主链路）
#   make run-comm        # 起 evs_comm（通信进程骨架）
#   make run-upgrade     # 起 evs_upgrade（ARGS="--status" / "--check" 等一次性动作）
#   make run-all         # ★ broker + 三个进程一起跑（开发态；日志 out/logs/*.log，Ctrl+C 一次全收）
#   make logs            # tail -f out/logs/*.log（配合 run-all）
#   make delete-record   # 删掉 out/recordings 下的录像产物（分段 + .json + 残留 .tmp）
#   make run-node        # 起 testnode（历史调试入口，需先打开 add_subdirectory(test)）
#   make test            # 依次跑 scripts/tests/run_t*.sh
#   make clean           # 清编译产物（保留 run.sh）
#   make help            # 看全部目标
#
# 可覆盖变量（写在命令后面）：
#   make JOBS=4
#   make BUILD=build-dbg CMAKE_FLAGS="-DCMAKE_BUILD_TYPE=Debug"
#   make CMAKE_FLAGS="-DBUILD_FREETYPE_OSD=ON" reconfigure
#   make run-node CFG=/abs/path/node.json
#   make distclean FORCE=1        # ⚠ 会连 $(BUILD)/run.sh 一起删
# ============================================================================

BUILD       ?= out
JOBS        ?= $(shell nproc 2>/dev/null || echo 4)
CMAKE       ?= cmake
CMAKE_FLAGS ?=
PLATFORM    ?= rk3588
APP         ?= EdgeVisionService
NODE        ?= testnode
MEDIA       ?= evs_media
COMM        ?= evs_comm
UPGRADE     ?= evs_upgrade
CFG         ?= ../config/node.json
COMM_CFG    ?= ../config/comm.json
UPGRADE_CFG ?= ../config/upgrade.json
# 设备侧 MQTT 服务端（broker）：二进制随 install/<平台> 入库，配置在 config/
BROKER_BIN  ?= install/$(PLATFORM)/sbin/mosquitto
BROKER_CONF ?= config/mosquitto.conf
PROC        ?= all
ARGS        ?=
FORCE       ?= 0
# 录像产物目录：record 节点把分段写到「进程 cwd / record.dir」，
# make run-* 都在 $(BUILD)/ 里起进程，config/node.json 的 dir=recordings → $(BUILD)/recordings
REC_DIR     ?= $(BUILD)/recordings

# $(BUILD)/run.sh 干的两件事：cwd 切到 $(BUILD)/、导出 $(BUILD)/lib 与 install/<平台>/lib
RUN_ENV = LD_LIBRARY_PATH="$(abspath $(BUILD)/lib):$(abspath install/$(PLATFORM)/lib):$$LD_LIBRARY_PATH"

# 运行目标的配方一律以 `exec` 结尾（见下面「运行」一节的说明）：
#   recipe 里有 `cd ... && ...` 就必须有 shell；Ctrl+C 会把 SIGINT 同时送到 make
#   和这个 shell。程序自己是捕获 SIGINT 正常退出（exit 0），但如果外层 shell 还活着，
#   它会被 SIGINT 打死 → make 认为「这条命令被中断了」，于是多打一行
#         make: *** [Makefile:131: run-media] Interrupt
#   看起来像报错，其实程序已经打印过「进程正常退出」。让 exec 把 shell **替换成**
#   被测程序后，make 的直接子进程就是程序本身（正常退出 0），这一行就消失了。

.DEFAULT_GOAL := all
.PHONY: all build configure reconfigure rebuild clean distclean delete-record \
        media comm upgrade proc run run-app run-broker run-media run-comm run-upgrade run-all logs run-node run-sh \
        test test-t5 info help

# ------------------------------------------------------------------ 构建
all: build

build:
	@test -f $(BUILD)/Makefile || $(MAKE) --no-print-directory configure
	$(CMAKE) --build $(BUILD) -j$(JOBS)

# 首次生成构建系统；改过 CMakeLists / 换了 CMAKE_FLAGS 后重跑（-S -B 幂等）
configure:
	$(CMAKE) -S . -B $(BUILD) -DCMAKE_EXPORT_COMPILE_COMMANDS=ON $(CMAKE_FLAGS)

reconfigure: configure

# 两步刻意串行：先清再编，避免 -j 下 clean 与 build 交错
rebuild:
	@$(MAKE) --no-print-directory clean
	@$(MAKE) --no-print-directory build

# ------------------------------------------------------------ 单进程构建
# 只编某个进程。target 始终存在（即使 EVS_PROCESS 没选中它，也只是
# EXCLUDE_FROM_ALL），所以随时可用，不需要为了「只编一个」重新 configure。
media:
	@test -f $(BUILD)/Makefile || $(MAKE) --no-print-directory configure
	$(CMAKE) --build $(BUILD) --target $(MEDIA) -j$(JOBS)

comm:
	@test -f $(BUILD)/Makefile || $(MAKE) --no-print-directory configure
	$(CMAKE) --build $(BUILD) --target $(COMM) -j$(JOBS)

upgrade:
	@test -f $(BUILD)/Makefile || $(MAKE) --no-print-directory configure
	$(CMAKE) --build $(BUILD) --target $(UPGRADE) -j$(JOBS)

# 改变「默认构建哪些进程」——写进 $(BUILD)/CMakeCache.txt，之后 `make` 一直生效：
#   make proc PROC=media   → 以后 make 只编媒体进程
#   make proc PROC=comm    → 以后 make 只编通信进程
#   make proc PROC=upgrade → 以后 make 只编升级进程
#   make proc PROC=all     → 恢复全都编（默认）
proc:
	$(CMAKE) -S . -B $(BUILD) -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DEVS_PROCESS=$(PROC) $(CMAKE_FLAGS)
	$(CMAKE) --build $(BUILD) -j$(JOBS)

# ------------------------------------------------------------------ 清理
clean:
	@if [ -f $(BUILD)/Makefile ]; then \
		$(CMAKE) --build $(BUILD) --target clean; \
		echo "clean: 已删除 $(BUILD)/ 下编译产物（保留 run.sh 等手工文件）"; \
	else \
		echo "clean: $(BUILD)/ 没有 CMake 缓存，跳过"; \
	fi

# 会删掉整个 $(BUILD)/，其中 run.sh 不入库；因此要求显式 FORCE=1
distclean:
	@if [ "$(FORCE)" != "1" ]; then \
		echo "拒绝执行：distclean 会 rm -rf $(BUILD)/，里面有："; \
		for f in $(BUILD)/run.sh; do \
			[ -e "$$f" ] && echo "    $$f   （重建方法见 docs/HANDOFF.md §1.5）"; \
		done; \
		echo "确认要删就执行：make distclean FORCE=1"; \
		exit 1; \
	fi
	@rm -rf $(BUILD)
	@echo "distclean: 已删除 $(BUILD)/（run.sh 需按 docs/HANDOFF.md §1.5 重建）"

# ------------------------------------------------------------ 录像产物清理
# record 节点的落盘目录 = 「进程 cwd / config 里的 record.dir」，不是源码目录：
#   make run-media / run-all 在 $(BUILD)/ 里起进程 → $(BUILD)/recordings
#   从仓库根直接跑 ./out/bin/evs_media config/node.json → ./recordings（本目标只提示，不删）
# 目录内容全是产物（fmp4/es/nv12 分段 + nv12 的 .json + 掉电/崩溃残留 .tmp），
# 删掉不影响构建与配置；下次开录时 RecordNode 会自己重建目录。
# 清别的位置：make delete-record REC_DIR=/abs/path/recordings
delete-record:
	@case "$(REC_DIR)" in ""|"/"|"."|"..") \
		echo "delete-record: REC_DIR='$(REC_DIR)' 非法，拒绝执行"; exit 1;; esac
	@if [ -d "$(REC_DIR)" ]; then \
		n=$$(find "$(REC_DIR)" -type f 2>/dev/null | wc -l); \
		sz=$$(du -sh "$(REC_DIR)" 2>/dev/null | cut -f1); \
		echo "delete-record: $(REC_DIR) 共 $$n 个文件 / $$sz，例如："; \
		find "$(REC_DIR)" -type f 2>/dev/null | head -3 | sed 's/^/    /'; \
		rm -rf "$(REC_DIR)"; \
		echo "delete-record: 已删除目录（下次开录时 RecordNode 自动重建）"; \
	else \
		echo "delete-record: 没有 $(REC_DIR)，无需删除"; \
	fi
	@if [ -d recordings ]; then \
		echo "提示: 仓库根还有 recordings/（曾从仓库根直接起进程时产生），需要时 rm -rf recordings"; \
	fi

# ------------------------------------------------------------------ 运行
# 等价 $(BUILD)/run.sh：切到 $(BUILD)/、导出两个库路径、起 bin/<name>；
# 关键差别：不依赖那个不入库的脚本，删掉 $(BUILD)/ 后照样能跑
#
# 配方末尾的 `exec` 不能删（原因见 RUN_ENV 上方的注释）：
#   有 exec → Ctrl+C 时只看到程序自己的「收到退出信号 → 有序退出 → 进程正常退出」；
#   没有 exec → 末尾多一行 `make: *** [Makefile:NNN: run-media] Interrupt`，
#              再往后 `echo $?` 得到 130（那是 make 被 Ctrl+C 打断的退出码，
#              不是程序崩溃；程序自身的返回值仍是 0）。
run run-app: build
	@cd $(BUILD) && $(RUN_ENV) exec ./bin/$(APP) $(ARGS)

run-node: build
	@test -x $(BUILD)/bin/$(NODE) || { \
		echo "run-node: $(BUILD)/bin/$(NODE) 不存在 —— 该可执行当前未参与构建。"; \
		echo "          原因：src/main/CMakeLists.txt 里 add_subdirectory(test) 处于注释状态（当前有意关闭）。"; \
		echo "          需要时取消注释后执行 make reconfigure && make。"; \
		exit 1; }; \
	cd $(BUILD) && $(RUN_ENV) exec ./bin/$(NODE) $(CFG)

# 单独起设备侧 MQTT 服务端（broker）——前台运行，Ctrl+C 停（mosquitto 是 MQTT 的"服务端"，
# 只有它会监听 1883；evs_comm 是客户端，连不上 broker 时会按退避间隔重试）。
#   make run-broker
#   make run-broker BROKER_CONF=/abs/xx.conf
# 不想跟终端绑死：后台起 `make run-broker &`，或用 systemd（scripts/deploy/evs-broker.service）。
run-broker:
	@test -x $(BROKER_BIN) || { \
		echo "run-broker: 缺 $(BROKER_BIN)（broker 二进制应随 install/$(PLATFORM) 入库）"; exit 1; }
	@test -f $(BROKER_CONF) || { \
		echo "run-broker: 缺配置 $(BROKER_CONF)"; exit 1; }
	@echo "run-broker: $(BROKER_BIN) -c $(BROKER_CONF)（Ctrl+C 停止）"
	@exec $(BROKER_BIN) -c $(BROKER_CONF)

run-media: media
	@cd $(BUILD) && $(RUN_ENV) exec ./bin/$(MEDIA) $(CFG)

run-comm: comm
	@cd $(BUILD) && $(RUN_ENV) exec ./bin/$(COMM) $(COMM_CFG)

# 默认 = 常驻模式；一次性动作用 ARGS 传，例如：
#   make run-upgrade ARGS="--status"
#   make run-upgrade ARGS="--check --dry-run"
#   make run-upgrade ARGS="--verify=../config/manifest.json"
run-upgrade: upgrade
	@cd $(BUILD) && $(RUN_ENV) exec ./bin/$(UPGRADE) $(UPGRADE_CFG) $(ARGS)

# 全栈一起跑（开发态：不用 sudo、不装 systemd）—— 脚本在 scripts/run/run-all.sh
#   顺序与 systemd 一致：broker 先起（evs-broker 的 Before=）→ media 再起
#   （upgrade 要等链路跑起来才有意义），停时 media 先停（有序 stop_all → FreeMem，
#   最多等 25 s），comm / upgrade 后停，broker 最后停
#   日志分文件写 $(BUILD)/logs/{broker,media,comm,upgrade}.log；Ctrl+C 一次全收
#   某个进程崩了 → 打印它的 rc，然后整体收尾（退出码非 0）；broker 挂在中间只告警
#   1883 已有进程在听时复用现有 broker（不接管、退出不停）；EVS_BROKER=0 可完全跳过
#   单独跑某一个仍然用 make run-broker / run-media / run-comm / run-upgrade
run-all: build
	@bash scripts/run/run-all.sh $(BUILD)

# 实时看三份日志（等价 tail -f $(BUILD)/logs/*.log）
logs:
	@ls $(BUILD)/logs/*.log >/dev/null 2>&1 || { \
		echo "logs: 还没有日志（先 make run-all）"; exit 1; }
	@tail -f $(BUILD)/logs/*.log

# 老用法兼容：$(BUILD)/run.sh 存在就走它（该脚本重建方法见 HANDOFF §1.5）
run-sh:
	@if [ -x $(BUILD)/run.sh ]; then \
		echo "run-sh: 走 $(BUILD)/run.sh"; \
		$(BUILD)/run.sh $(APP) $(ARGS); \
	else \
		echo "run-sh: $(BUILD)/run.sh 不存在（不入库）；请用 make run / make run-node"; \
		exit 1; \
	fi

# ------------------------------------------------------------------ 测试
# ⚠ 已知不一致：scripts/tests/run_t*.sh 内部写死 build/（-B build、--build build、
#   -L build/lib、./build/bin/xxx），与默认 BUILD=out 不同；统一路径属待办
#   （见 docs/history/TESTLOG.md §5.18「未做/受限」）。因此 test 会操作 build/。
test: build
	@echo "⚠ 验收脚本写死 build/（非 $(BUILD)/），见 docs/history/TESTLOG.md §5.18 未做项"
	@set -e; for s in scripts/tests/run_t*.sh; do \
		echo "=== $$s ==="; \
		bash "$$s"; \
	done

test-t5: build
	@echo "⚠ 同上：run_t5_builder.sh 写死 build/，且需先取消 add_subdirectory(test) 注释"
	@./scripts/tests/run_t5_builder.sh config/node.json

# ------------------------------------------------------------------ 信息
info:
	@echo "BUILD       = $(BUILD)$(if $(wildcard $(BUILD)/Makefile),（已 configure）,（未 configure，make 会自动生成）)"
	@echo "JOBS        = $(JOBS)"
	@echo "PLATFORM    = $(PLATFORM)"
	@echo "CMAKE_FLAGS = $(CMAKE_FLAGS)"
	@echo "APP / NODE  = $(APP) / $(NODE)"
	@printf "EVS_PROCESS = "; if [ -f $(BUILD)/CMakeCache.txt ]; then \
		grep '^EVS_PROCESS:' $(BUILD)/CMakeCache.txt | cut -d= -f2; \
	else echo "(未 configure，默认 all)"; fi
	@echo "CFG         = $(CFG)"
	@printf "BROKER      = %s -c %s" "$(BROKER_BIN)" "$(BROKER_CONF)"; \
		if [ -x "$(BROKER_BIN)" ]; then echo "（可执行）"; else echo "（不存在！）"; fi
	@printf "REC_DIR     = %s" "$(REC_DIR)"; \
		if [ -d "$(REC_DIR)" ]; then \
			echo "（$$(find "$(REC_DIR)" -type f 2>/dev/null | wc -l) 个文件，$$(du -sh "$(REC_DIR)" 2>/dev/null | cut -f1)）"; \
		else echo "（不存在）"; fi
	@echo -n "CMAKE       = "; $(CMAKE) --version 2>/dev/null | head -1 || echo "未安装"
	@echo -n "CXX         = "; $(CXX) --version 2>/dev/null | head -1 || echo "未安装"

help:
	@echo "EdgeVisionService · 顶层 Makefile（薄包装，规则归 CMake）"
	@echo ""
	@echo "  构建"
	@echo "    make / make all      configure（首次，自动）+ cmake --build -j JOBS"
	@echo "    make configure       只生成构建系统（含 compile_commands.json）"
	@echo "    make reconfigure     同上（改过 CMakeLists / CMAKE_FLAGS 后用）"
	@echo "    make rebuild         先 clean 再 build"
	@echo "    make clean           清编译产物（保留 $(BUILD)/run.sh）"
	@echo "    make distclean       删整个 $(BUILD)/（必须 FORCE=1）"
	@echo ""
	@echo "  运行（不依赖 $(BUILD)/run.sh）"
	@echo "    make run             $(APP)"
	@echo "    make run ARGS=...    带参数"
	@echo "    make run-node        $(NODE) ../config/node.json"
	@echo "    make run-node CFG=/abs/path/node.json"
	@echo "    make run-sh          走老脚本 $(BUILD)/run.sh（存在时）"
	@echo ""
	@echo "  进程（源码在 src/main/media/ · src/main/comm/ · src/main/upgrade/）"
	@echo "    make media           只编 $(MEDIA)"
	@echo "    make comm            只编 $(COMM)"
	@echo "    make upgrade         只编 $(UPGRADE)"
	@echo "    make proc PROC=media 改默认进程集（all | media | comm | upgrade | 组合）"
	@echo "    make run-broker      起设备侧 MQTT 服务端（$(BROKER_BIN) -c $(BROKER_CONF)）"
	@echo "    make run-media       起 $(MEDIA)（CFG=$(CFG)）"
	@echo "    make run-comm        起 $(COMM)（COMM_CFG=$(COMM_CFG)）"
	@echo "    make run-upgrade     起 $(UPGRADE)（UPGRADE_CFG=$(UPGRADE_CFG)，ARGS=\"--status\"/\"--check\"）"
	@echo "    make run-all         ★ broker + 三进程一起跑（日志 $(BUILD)/logs/*.log，Ctrl+C 一次全收）"
	@echo "    make logs            tail -f $(BUILD)/logs/*.log"
	@echo ""
	@echo "  录像产物（record 节点，落盘目录 $(REC_DIR)）"
	@echo "    make delete-record   删掉 $(REC_DIR)（分段 + .json + 残留 .tmp）"
	@echo "    make delete-record REC_DIR=/abs/path/recordings   清别的位置"
	@echo ""
	@echo "  测试 / 信息"
	@echo "    make test            依次跑 scripts/tests/run_t*.sh"
	@echo "    make test-t5         只跑 T5 builder 验收"
	@echo "    make info            打印构建参数与 configure 状态"
