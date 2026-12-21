# 架构设计文档 (Architecture)

## 1. 线程模型与数据流

本项目采用游戏服务器经典的 **Multi-Reactor I/O + 单线程游戏逻辑主循环** 架构：

```text
                       ┌─────────────────────────┐
  TCP Connections ───▶ │  Acceptor EventLoop     │ (accept + round-robin)
                       └───────────┬─────────────┘
                                   │
             ┌─────────────────────┴─────────────────────┐
             ▼                                           ▼
   ┌────────────────────┐                      ┌────────────────────┐
   │ Worker EventLoop 1 │                      │ Worker EventLoop N │
   │ (epoll / kqueue)   │                      │ (epoll / kqueue)   │
   │ readv + Codec 解包  │                      │ readv + Codec 解包  │
   └─────────┬──────────┘                      └─────────┬──────────┘
             │ push NetEvent                             │ push NetEvent
             └─────────────────────┬─────────────────────┘
                                   ▼
                         ┌───────────────────┐
                         │    MpscQueue      │ (批量 swap 取出)
                         └─────────┬─────────┘
                                   ▼
                    ┌─────────────────────────────┐
                    │   Game Logic Thread (10Hz)  │
                    │  - GameWorld 状态模拟        │
                    │  - AoiGrid 九宫格视野裁剪     │
                    │  - TimingWheel 心跳超时检测   │
                    │  - Leaderboard 排行榜        │
                    └──────────────┬──────────────┘
                                   │ conn->send() -> queueInLoop()
                                   ▼
                     回投至连接所属 Worker EventLoop 发送
```

### 为什么游戏逻辑层采用单线程？
1. **消除业务锁竞争**：贪吃蛇的移动、吃食物、碰撞判定、死亡掉落、AOI 更新强耦合，如果在逻辑层加细粒度锁，不仅易死锁且上下文切换开销大。
2. **行为确定性**：固定 Tick 顺序推进（移动 -> 碰撞 -> 结算 -> 视野广播），方便单元测试复现与后续扩展回放/观战。
3. **横向扩展友好**：I/O 收发和协议解包由多 Worker 线程并行分摊；后续拆分为多房间时，可将不同房间分配给多个逻辑线程（Actor 模型）。

---

## 2. 跨平台 I/O 多路复用 (`Poller`)

* Linux (`__linux__`)：`EpollPoller`（`epoll_create1` / `epoll_ctl` / `epoll_wait`）
* macOS (`__APPLE__`)：`KqueuePoller`（`kqueue` / `kevent` 增量维护 `EVFILT_READ` 与 `EVFILT_WRITE`）
* 跨线程唤醒：使用非阻塞 `pipe()` 实现跨平台 `EventLoop::wakeup()`，允许游戏逻辑线程在发送下行数据包后立即唤醒处于阻塞等待的 I/O 线程。

---

## 3. 九宫格 AOI 视野管理 (`AoiGrid`)

* 将 $W \times H$ 地图按 `aoi_cell_size` 划分为若干网格单元。
* 每条蛇按蛇头位置挂载到对应网格，每个食物按坐标挂载到对应网格。
* 蛇跨格移动时在 $O(1)$ 时间内完成旧格移除与新格插入。
* 每次快照广播仅查询观察者所在格及周围 8 格（3x3 区域）内的蛇与食物，将广播复杂度从全局 $O(N^2)$ 降低为局部 $O(N \cdot k)$。

---

## 4. $O(1)$ 时间轮 (`TimingWheel`)

* 采用带圈数（`rounds`）计数的哈希时间轮：
  * `schedule(delay_ticks, cb)`：$O(1)$ 插入对应槽位并记录迭代器。
  * `cancel(timer_id)`：$O(1)$ 从链表删除。
  * `tick()`：推进指针，处理当前槽中 `rounds == 0` 的到期回调。
* 用于管理海量连接的心跳超时检测，避免每 Tick 遍历全量连接或维护 $O(\log N)$ 堆频繁重排。

---

## 5. 配置表导表管线 (`tools/config_pipeline.py`)

```text
configs/csv/*.csv  ──▶  config_pipeline.py (类型/范围/主键校验)
                              ├──▶ src/game/generated_config.h (C++ 编译期强类型常量)
                              └──▶ configs/generated/game_config.json (运行时/工具可读快照)
```

任何非法配置（如越界数值、重复主键、权重全为 0）会在构建期直接拦截报错，避免线上运行期崩溃。
