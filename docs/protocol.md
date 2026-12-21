# 二进制通信协议规范 (Protocol Spec)

所有多字节整型均采用 **大端序（Big-Endian / Network Byte Order）**。字符串采用 `[uint16 length][UTF-8 bytes]` 编码。

## 1. 通用帧格式（12 字节固定包头）

```text
 0       1       2       3       4       5       6       7
+-------+-------+-------+-------+-------+-------+-------+-------+
|     Magic (0x534E 'SN')       |            MsgId              |
+-------+-------+-------+-------+-------+-------+-------+-------+
|                          Seq (u32)                            |
+-------+-------+-------+-------+-------+-------+-------+-------+
|                      PayloadLen (u32)                         |
+-------+-------+-------+-------+-------+-------+-------+-------+
|                     Payload (0..65536 B) ...                  |
+---------------------------------------------------------------+
```

* `Magic` (`uint16`)：固定为 `0x534E`，校验不通过服务端立即断开连接。
* `MsgId` (`uint16`)：消息类型 ID。
* `Seq` (`uint32`)：递增序列号，用于调试追踪。
* `PayloadLen` (`uint32`)：载荷字节长度，上限 `65536`（64 KiB），超过即判定非法包并断开。

---

## 2. 消息列表

| MsgId | 名称 | 方向 | 载荷格式 |
| :--- | :--- | :--- | :--- |
| `1` | `C2S_LOGIN` | Client -> Server | `name: string` (最大 32 字节) |
| `2` | `S2C_LOGIN_RESP` | Server -> Client | `player_id: u32`, `map_width: u16`, `map_height: u16`, `tick_rate: u16` |
| `3` | `C2S_HEARTBEAT` | Client -> Server | `client_ts: u64` |
| `4` | `S2C_HEARTBEAT` | Server -> Client | `client_ts: u64`, `server_ts_ms: u64` |
| `5` | `C2S_INPUT` | Client -> Server | `dir: u8` (0=Up,1=Down,2=Left,3=Right), `boost: u8` (0/1) |
| `6` | `C2S_RESPAWN` | Client -> Server | 空 |
| `7` | `S2C_WORLD_SNAPSHOT` | Server -> Client | 见下方快照结构 |
| `8` | `S2C_LEADERBOARD` | Server -> Client | `online_count: u32`, `count: u16`, `[player_id: u32, name: string, score: u32] * count` |
| `9` | `S2C_PLAYER_DEAD` | Server -> Client | `killer_id: u32` (0=撞墙/自撞), `final_score: u32`, `reason: string` |

---

## 3. `S2C_WORLD_SNAPSHOT` 详细载荷

```text
tick        : u32
self_id     : u32
self_alive  : u8   (0=dead, 1=alive)
self_score  : u32
snake_count : u16
  repeat snake_count:
    player_id : u32
    name      : string
    score     : u32
    dir       : u8
    boosting  : u8
    body_len  : u16
    body      : [(x: u16, y: u16)] * body_len
food_count  : u16
  repeat food_count:
    food_id   : u32
    type_id   : u8
    x         : u16
    y         : u16
```
