# Snake Server

基于 C++17 实现的多人联机贪吃蛇服务器，包含跨平台 Multi-Reactor 网络层、自定义二进制协议、九宫格 AOI、CSV 配置表校验与代码生成脚本、并发压测机器人以及 Web / 终端客户端。

## 主要功能

* **网络层 (`src/net/`)**
  * 抽象 `Poller` 接口，Linux 下使用 `epoll`，macOS 下使用 `kqueue`。
  * 采用 1 Acceptor + N Worker I/O 线程 + 1 独立游戏逻辑线程架构；I/O 线程负责非阻塞收发与协议解包，通过 `MpscQueue` 批量投递给逻辑线程，业务逻辑层无锁执行。
  * 开启 `TCP_NODELAY` 降低小包延迟；封装 `Buffer`（`readv` 配合栈缓冲减少系统调用与内存预分配）和 $O(1)$ 时间轮 `TimingWheel` 管理连接心跳超时。
* **通信协议 (`src/protocol/`)**
  * 12 字节大端固定包头（Magic + MsgID + Seq + PayloadLen），处理 TCP 粘包、半包，并限制单包最大长度（64 KiB）防止恶意大包导致内存异常。
* **游戏逻辑 (`src/game/`)**
  * 固定频率 Tick 状态同步（默认 10Hz，支持命令行覆盖）、防 180° 反向转向校验、加速消耗长度掉食物、碰撞判定与死亡掉落、重生冷却、Top-N 实时排行榜。
  * 九宫格 AOI 视野管理 (`AoiGrid`)：仅向玩家广播周围 3×3 网格内的蛇与食物；支持通过 `--no-aoi` 关闭 AOI 对比带宽开销，服务端会定期输出 Tick 耗时与 AOI 裁剪比例。
* **工具与客户端 (`tools/`, `scripts/`)**
  * 配置表管线 (`tools/config_pipeline.py`)：读取 `configs/csv/*.csv`，校验字段类型、取值范围和主键唯一性，生成 `src/game/generated_config.h` 与 JSON 配置快照。
  * 并发压测工具 (`tools/load_test.py`)：基于 `asyncio` 模拟并发机器人，统计连接成功率、消息速率、吞吐量与心跳 RTT（Avg / P95 / P99）。
  * Web 客户端与网关 (`tools/web_gateway.py`, `tools/web_client/index.html`)：基于 Python 标准库实现 WebSocket-to-TCP 网关，前端通过 HTML5 Canvas 进行 60 FPS 帧间插值渲染，支持皮肤切换、跟随/全图视角切换、小地图和九宫格 AOI 视野框显示。
  * 终端客户端 (`tools/play_client.py`)：基于 Python 标准库 `curses`，可在终端直接联机测试。

## 构建与运行

### 1. 构建与测试

```bash
# 默认：导表 + Debug 构建（开启 ASan/UBSan）+ 单元测试
./scripts/build_and_test.sh

# 附带 30 机器人端到端集成测试
./scripts/build_and_test.sh --e2e

# Release 模式构建（用于性能压测）
./scripts/build_and_test.sh --release
```

使用 CLion 时可直接打开项目根目录识别 `CMakeLists.txt`。

### 2. 启动服务端与客户端

终端 1 启动 C++ 服务端：

```bash
./build/Debug/snake_server --port 9000 --io-threads 2
```

终端 2 启动 Web 网关，然后浏览器访问 `http://127.0.0.1:8080`：

```bash
python3 tools/web_gateway.py --web-port 8080 --server-port 9000
```

也可以直接用终端客户端连接：

```bash
python3 tools/play_client.py --host 127.0.0.1 --port 9000 --name Alice
```

操作：`WASD` / 方向键转向，`Space` 开关加速，`R` 死亡后复活。

### 3. 并发压测与 AOI 对比

```bash
# 开启 AOI
./build/Release/snake_server --port 9000

# 启动 100 个并发机器人压测 15 秒
python3 tools/load_test.py --host 127.0.0.1 --port 9000 --bots 100 --duration 15

# 关闭 AOI 对比服务端 tx KB/s 与客户端接收带宽
./build/Release/snake_server --port 9000 --no-aoi
```

## 目录结构

```text
snake-server/
├── CMakeLists.txt
├── Dockerfile                    # Linux (epoll) 构建与运行环境
├── .github/workflows/ci.yml      # GitHub Actions (Linux epoll + ASan + E2E)
├── configs/
│   ├── csv/                      # 策划配置源表 (game_rules.csv, food_types.csv)
│   └── generated/                # 导表脚本生成的 JSON 快照
├── docs/
│   ├── architecture.md           # 线程模型、网络架构与 AOI 说明
│   └── protocol.md               # 二进制通信协议定义
├── scripts/
│   └── build_and_test.sh         # 导表、编译、单测与 E2E 脚本
├── src/
│   ├── common/                   # 线程安全日志、MpscQueue
│   ├── net/                      # Buffer、Poller(epoll/kqueue)、TimingWheel、TcpServer
│   ├── protocol/                 # 消息定义与帧编解码器 (Codec)
│   ├── game/                     # AoiGrid、GameWorld、GameServer、生成配置头文件
│   └── main.cpp                  # CLI 参数解析与信号处理
├── tests/
│   └── test_main.cpp             # 单元测试与回环集成测试
└── tools/
    ├── config_pipeline.py        # CSV 校验与 C++/JSON 导表脚本
    ├── protocol_py.py            # Python 协议编解码公共模块
    ├── load_test.py              # 多机器人异步压测工具
    ├── play_client.py            # curses 终端客户端
    ├── web_gateway.py            # WebSocket-to-TCP 网关
    └── web_client/index.html     # HTML5 Canvas 客户端
```

## 文档

* 架构设计：[docs/architecture.md](docs/architecture.md)
* 通信协议：[docs/protocol.md](docs/protocol.md)
