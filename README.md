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
  * **Web 图形界面与网关 (`tools/web_gateway.py`, `tools/web_client/index.html`)**：零依赖 RFC 6455 WebSocket-to-TCP 网关 + 全屏 HTML5 Canvas 竞技场，支持 **60 FPS 帧间平滑插值、有机管状蛇身/双眼/吐信子/榜首皇冠建模、6 套可选皮肤、跟随视角/全图视角切换、实时小地图、粒子特效**与**九宫格 AOI 视野框可视化**。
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

## 后续完善方向（Engineering Roadmap）

项目当前已完成单服核心闭环（网络层 + 协议层 + 游戏世界 + AOI + 导表管线 + 压测/可视化工具），后续可按游戏服务器真实生产演进路径分阶段迭代：

### Phase 1：协议层与同步算法优化
* **Protobuf / FlatBuffers 接入**：在 `src/protocol/` 抽象序列化层，将当前手写二进制载荷迁移至 Protobuf，支持字段演进与前后向兼容。
* **状态增量同步（Delta Compression）**：目前每 Tick 下发视野内完整蛇身与食物快照，后续改为仅同步“新增/移动/移除”增量事件（Entity Enter / Move / Leave），预计可再降低 60%~80% 下行带宽。
* **客户端预测与服务端和解（Client-Side Prediction）**：在现有 60FPS 插值基础上引入本地输入预测与延迟补偿，改善高延迟（>100ms）弱网手感。
* **360° 自由角度移动模型**：将离散网格移动升级为连续二维坐标 + 空间哈希/四叉树碰撞检测，进一步贴近《Slither.io》/《贪吃蛇大作战》物理手感。

### Phase 2：核心游戏玩法与房间系统
* **多房间匹配与分线架构**：抽象 `RoomManager` 管理多个独立 `GameWorld`（支持快速匹配、自定义房间号、观战模式与房间满员自动扩容），并支持多逻辑线程（Actor 模型）横向扩展。
* **丰富道具与技能机制**：通过策划 CSV 配置表驱动新增磁铁（扩大吸食半径）、加速护盾、双倍积分、地图缩圈（大逃杀模式）等玩法模块。
* **皮肤与外观同步**：在登录协议中携带玩家所选 `skin_id`，实现全服可见个性化皮肤与击杀播报（Kill Feed）。

### Phase 3：持久化、高可用与分布式拆分
* **Redis 实时排行榜 + 异步 MySQL 落库**：使用 Redis ZSet 承接全服/赛季排行榜；新增独立持久化线程池异步写入玩家历史最高分与对局战绩，严禁阻塞游戏主 Tick。
* **独立 C++ Gateway 网关服拆分**：将目前用于 Web 的 Python 网关下沉为高性能 C++ Gateway（统一承接 TCP / WebSocket / KCP 接入、鉴权、限流与协议转发），实现接入层与逻辑层解耦。
* **配置热更新（Hot-Reload）与优雅停服**：支持 `SIGHUP` 或管理端指令不停服重载策划数值表，以及停服前广播倒计时与状态安全落盘。
* **断线重连与会话保持**：引入 Token 鉴权与短暂掉线托管窗口（如 10 秒内重连无缝接管原蛇身）。

### Phase 4：性能优化与可观测性闭环
* **内存池 / 对象池深度优化**：针对高频分配的协议包、网络 `Buffer` 与实体快照引入定长内存池与零拷贝发送缓冲区，减少堆分配抖动。
* **心跳与高频小包低延迟路径**：评估将 `C2S_HEARTBEAT` 在 I/O 线程直通回复或提升逻辑 Tick 至 20~30Hz，将 P99 响应延迟压低至 10ms 以内。
* **可观测性与基准压测报告**：暴露 Prometheus `/metrics` 监控端点（在线数、Tick 耗时分布、队列积压、AOI 裁剪率、FD/内存占用），使用 `perf` + 火焰图完成多轮 Release 压测调优并沉淀优化对比报告。

### Phase 5：工程工具链与研发效能提升
* **策划配置表管线增强**：支持直接读取 `.xlsx`、跨表外键校验、差分热更包生成，并同步生成 C++ / Python / TypeScript 多端配置定义。
* **对局录制与回放调试工具（Replay）**：录制服务端输入流与随机种子，支持离线确定性回放，用于定位线上偶发碰撞 Bug 与回归测试。
* **自动化压测与混沌测试**：在 CI 中扩展高并发压测门槛、随机畸形包 Fuzzing 测试与断网/弱网模拟测试。
