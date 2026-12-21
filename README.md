# Snake Server (C++17 Multiplayer Game Server)

一个基于 **C++17** 开发的轻量级**多人实时联机贪吃蛇游戏服务器**，围绕游戏服务器核心工程实践打造：**跨平台 Multi-Reactor 网络层、自定义二进制帧协议、单线程固定 Tick 游戏主循环、九宫格 AOI 视野裁剪、时间轮心跳管理、策划 CSV 导表校验管线、多机器人并发压测工具与终端联机客户端**。

## 核心特性

* **跨平台 Multi-Reactor 网络架构 (`src/net/`)**
  * 抽象 `Poller` 接口，在 **Linux 下使用 `epoll`**，在 **macOS 下使用 `kqueue`**，本地开发与 Linux 线上/CI 无缝切换。
  * **1 Acceptor + N Worker I/O 线程 + 1 独立游戏逻辑线程**：I/O 线程负责非阻塞收发与协议解包，通过批量 `MpscQueue` 与游戏逻辑线程解耦，业务模块全程无锁。
  * 开启 `TCP_NODELAY` 降低小包延迟，封装 `Buffer`（`readv` 零拷贝栈缓冲）和 $O(1)$ 旋转时间轮 `TimingWheel` 管理心跳超时。
* **自定义二进制通信协议 (`src/protocol/`)**
  * 12 字节大端固定包头（Magic + MsgID + Seq + PayloadLen），完整处理 TCP 粘包、半包，内置最大包长校验防止 OOM 攻击。
* **多人游戏核心模块 (`src/game/`)**
  * 固定频率 Tick 状态同步（默认 10Hz，可配置）、方向合法性校验（防 180° 反向自杀）、加速消耗长度掉食物、死亡掉落、重生冷却与 Top-N 实时排行榜。
  * **九宫格 AOI 视野管理 (`AoiGrid`)**：支持通过 `--no-aoi` 开关做 A/B 带宽对比压测，并实时统计 AOI 裁剪比例与 Tick 耗时。
* **游戏研发工程工具链 (`tools/`, `scripts/`)**
  * **配置表管线 (`tools/config_pipeline.py`)**：解析 `configs/csv/*.csv`，校验字段类型、上下界与主键唯一性，自动生成 C++ 强类型头文件 `src/game/generated_config.h` 与 JSON。
  * **并发压测工具 (`tools/load_test.py`)**：基于 `asyncio` 模拟并发机器人，输出 QPS、吞吐量与心跳 RTT（Avg / P95 / P99）。
  * **Web 图形界面与网关 (`tools/web_gateway.py`, `tools/web_client/index.html`)**：零依赖 RFC 6455 WebSocket-to-TCP 网关 + HTML5 Canvas 界面，支持浏览器直接多人联机游玩、实时排行榜、延迟显示以及**九宫格 AOI 视野框可视化**。
  * **终端多人客户端 (`tools/play_client.py`)**：基于 Python 标准库 `curses`（零第三方依赖），可开多个终端窗口直接联机游玩。

---

## 快速开始

### 1. 一键导表、构建并运行单元测试（默认开启 ASan/UBSan）

```bash
./scripts/build_and_test.sh
```

附带端到端 30 机器人集成压测：

```bash
./scripts/build_and_test.sh --e2e
```

Release 模式构建（用于性能压测）：

```bash
./scripts/build_and_test.sh --release
```

> 使用 **CLion** 时，直接打开 `snake-server` 根目录即可自动识别 `CMakeLists.txt` 并构建 `snake_server` 与 `snake_tests`。

### 2. 启动服务器并在浏览器图形界面联机游玩

终端 1 — 启动 C++ 服务端：

```bash
./build/Debug/snake_server --port 9000 --io-threads 2
```

终端 2 — 启动零依赖 Web 网关，然后浏览器打开 `http://127.0.0.1:8080`（可开多个标签页多人联机，或同时运行 `load_test.py` 观看几十个机器人混战）：

```bash
python3 tools/web_gateway.py --web-port 8080 --server-port 9000
```

（可选）也可以使用终端字符版客户端：

```bash
python3 tools/play_client.py --host 127.0.0.1 --port 9000 --name Alice
```

操作说明：`WASD` / 方向键转向，`Space` 开关加速，`R` 死亡后重生。

### 3. 运行多机器人压测 & AOI 带宽对比

```bash
# 服务端（AOI 开启）
./build/Release/snake_server --port 9000

# 压测 100 个并发机器人持续 15 秒
python3 tools/load_test.py --host 127.0.0.1 --port 9000 --bots 100 --duration 15

# 对比测试：关闭 AOI（--no-aoi），观察服务端 tx KB/s 和客户端 Rx 带宽变化
./build/Release/snake_server --port 9000 --no-aoi
```

---

## 目录结构

```text
snake-server/
├── CMakeLists.txt
├── Dockerfile                    # Linux (epoll) 构建与运行环境
├── .github/workflows/ci.yml      # GitHub Actions (Linux epoll + ASan + E2E)
├── configs/
│   ├── csv/                      # 策划配置源表 (game_rules.csv, food_types.csv)
│   └── generated/                # 管线生成的 JSON 配置快照
├── docs/
│   ├── architecture.md           # 线程模型、网络架构与 AOI 设计文档
│   └── protocol.md               # 二进制通信协议规范
├── scripts/
│   └── build_and_test.sh         # 一键导表 + 编译 + 单测 + E2E 脚本
├── src/
│   ├── common/                   # 线程安全日志、批量 MpscQueue
│   ├── net/                      # Buffer、Poller(epoll/kqueue)、TimingWheel、TcpServer
│   ├── protocol/                 # 消息定义与帧编解码器 (Codec)
│   ├── game/                     # AoiGrid、GameWorld、GameServer、自动生成配置头文件
│   └── main.cpp                  # CLI 参数解析与优雅退出
├── tests/
│   └── test_main.cpp             # 单元测试 + 真实回环集成测试
└── tools/
    ├── config_pipeline.py        # CSV 校验与 C++/JSON 导表管线
    ├── protocol_py.py            # Python 协议编解码公共库
    ├── load_test.py              # 多机器人异步压测工具
    └── play_client.py            # curses 终端多人联机客户端
```

## 文档

* 架构设计：[docs/architecture.md](docs/architecture.md)
* 通信协议：[docs/protocol.md](docs/protocol.md)

## 后续可扩展方向（Roadmap）

1. **Protobuf 接入**：将 `protocol/` 载荷序列化替换为 Protobuf，并配合导表管线生成协议与配置绑定。
2. **房间系统与匹配服**：支持多房间隔离（每个房间独立 `GameWorld`）与观战模式。
3. **Redis 排行榜 + 异步 MySQL 战绩落库**：独立持久化线程池异步写入，不阻塞逻辑 Tick。
4. **帧增量同步 / 状态压缩**：对静态蛇身与食物下发 Delta 增量而非全量视野快照，进一步降低下行带宽。
