# 珊瑚灯 ESP32 / Gizwits GAgent BLE 协议技术文档
**版本：v0.2（2026-08-09）**  
适用对象：益科达/索迪水族灯小程序模板 `com.gizwits.wx.suodi.waterLight`，机智云 GAgent BLE 设备。
本文档基于用户提供的 Android 蓝牙日志、微信小程序 `.wxapkg`、waterLight 分包、机智云通用 SDK 及产品配置进行静态逆向。文档同时描述当前 ESP32 网关工程的实现状态。
## 1. 结论摘要
该灯的 BLE 层只提供一个 GAgent 双向数据通道；业务控制不是“写一个固定开关特征值”，而是由小程序本地把数据点编码为 GAgent `0x0093` 帧，再通过 `ABF7` Write Without Response 发送。设备状态通过同一 `ABF7` 的 Notify 返回。
当前 ESP32 工程已经实现 BLE 扫描/连接、ABF0/ABF7 发现、Notify、Bind/Login、开关灯、原始 HEX 调试、无密码 SoftAP、80 端口网页和串口日志。场景、实时调光、曲线定时、独立定时开关、时间同步、群控的业务协议已从源码中解析，但尚未全部封装为当前固件 API。
### 1.1 可信度标记
| 标记 | 含义 | 说明 |
| --- | --- | --- |
| A | 实机日志确认 | 直接由 Android 蓝牙日志/连接行为确认。 |
| B | 小程序源码确认 | 由解包后的 waterLight 小程序、机智云 SDK 或产品配置直接确认。 |
| C | 交叉验证 | 源码结论与蓝牙日志长度/时序等互相吻合。 |
| D | 推导/待实机 | 由已确认的 pack 算法推导，尚未在目标灯上逐项实测。 |

`B*` 表示产品 JSON 没有直接给出该 binary 数据点的 position 描述，但 waterLight 源码以固定长度数组使用该字段，且机智云 packer 对数组的处理路径只能对应 binary，因此其类型/长度具有很高置信度。
## 2. 产品与 BLE 识别
| 项目 | 值 | 可信度 |
| --- | --- | --- |
| 产品名 | 蓝牙水族灯 | B |
| productKey | `c25270dec5c84e44b7086b6270b6c0af` | B |
| 模板 | `com.gizwits.wx.suodi.waterLight` | B |
| 小程序模板版本 | 1.5.5 | B |
| 传输方式 | BLE / GizAdapterWifiBle | B |
| 目标设备名 | `XPG-GAgent-YOUR_DEVICE_ID` | A/B |
| 目标 MAC（本次样机） | `D0:5F:7D:B8:73:6F` | A |
| Service | `0000ABF0-0000-1000-8000-00805F9B34FB` | A/B |
| Characteristic | `0000ABF7-0000-1000-8000-00805F9B34FB` | A/B |
| ABF7 属性 | Write Without Response + Notify (`0x14`) | A |
| Android Handle | Value `0x0010` / CCCD `0x0011` | A |

### 2.1 传输链路
```text
Web / Home Assistant / MQTT (后续)
            | Wi-Fi
            v
          ESP32
            | BLE Central
            v
  Service ABF0 / Characteristic ABF7
            | GAgent frame
            v
       XPG-GAgent -> 灯控 MCU
```
小程序原实现将 BLE 写数据按 **20 字节**切片，切片间延迟约 **10 ms**。接收端应做流式重组，不能假设一次 Notify 就是一整帧。
## 3. GAgent 会话与帧格式
### 3.1 基础帧
```text
00 00 00 03 | VAR_LEN | FLAG | CMD_H CMD_L | [SN 4 bytes] | CONTENT...

Header      = 00 00 00 03
VAR_LEN     = 7-bit group variable length，编码后续 body 长度
FLAG        = 1 byte
CMD         = 2 bytes
SN          = CMD 0093/0094 时存在，4 bytes
```
`VAR_LEN` 采用 7-bit 分组的变长编码；小包通常只有 1 字节。
### 3.2 已知命令
| CMD | 方向/名称 | 内容 |
| --- | --- | --- |
| 0006 | App/ESP32 → GAgent：Bind Request | 无业务内容 |
| 0007 | GAgent → App/ESP32：Bind Response | 2-byte BE passcode 长度 + ASCII passcode |
| 0008 | App/ESP32 → GAgent：Login Request | 2-byte BE passcode 长度 + ASCII passcode |
| 0009 | GAgent → App/ESP32：Login Response | content[0] == 0 表示成功 |
| 0093 | App/ESP32 → Device：数据点控制 | 4-byte SN + action + mask + data |
| 0094 | Device → App/ESP32：数据点状态/响应 | 4-byte SN + action + payload |

### 3.3 Bind/Login 状态机
```text
Connect ABF0/ABF7
  -> Enable Notify
  -> TX 0006 Bind
  <- RX 0007 + passcode
  -> TX 0008 + passcode
  <- RX 0009, result=0
  -> READY
  -> 0093 datapoint traffic
```
Bind 固定帧：
```text
00 00 00 03 03 00 00 06
```
## 4. 变长数据点（Adaptive Datapoint）编码
该产品的协议类型为 `var_len`。小程序 SDK 对 App→Dev 控制使用 action `0x11`（十进制 17，“App 下发变长数据到 Dev”）。
```text
0093 CONTENT =
    SN[4]
    ACTION = 11
    DP_MASK[5]
    DP_DATA[...]
```
产品数据点 ID 最大为 34，因此 mask 固定占 5 字节。mask 的 **最低有效位对应 DP1**，即选择 DP1 时为 `00 00 00 00 01`。
### 4.1 SDK 编码规则
| 类型 | 编码 |
| --- | --- |
| bool | 按 bit 打包；true=1，false=0。相邻选中的 bool/enum 可能共用一个字节。 |
| enum | 编码为枚举索引，按配置 bit 长度打包。 |
| uint8/16/32 | raw = round((value - addition) / ratio)，按配置字节宽度高位在前。 |
| binary | 数组/HEX 按配置长度原样写入，长度不足时左侧补 0（SDK 行为）。 |

本产品需特别注意：`mode` 和 `deviceType` 的 `addition=1`，因此业务值 1 在线路上编码为 0，业务值 7 在线路上编码为 6。
### 4.2 通用打包伪代码
```text
selected = datapoints present in request
mask = 5 bytes, set bit (id - 1) for each selected datapoint
payload = encode selected datapoints in configuration order

action_payload = [0x11] + mask + payload
body = [0x00] + [0x00,0x93] + [0,0,0,0] + action_payload
frame = [0,0,0,3] + encode_var_len(len(body)) + body
```
## 5. 数据点总表
| ID | 名称 | 类型 | 线宽 | 业务含义 | 可信度 |
| --- | --- | --- | --- | --- | --- |
| 1 | onOff | bool | 1 bit | 开关灯 | B/C |
| 2 | haveColour | uint8 | 1 byte | 启用的颜色/通道数量，0~10 | B |
| 3 | colour1 | binary | 18 bytes | 第1路颜色/亮度槽位与定时曲线数据 | B* |
| 4 | colour2 | binary | 18 bytes | 第2路颜色/亮度槽位与定时曲线数据 | B* |
| 5 | colour3 | binary | 18 bytes | 第3路颜色/亮度槽位与定时曲线数据 | B* |
| 6 | colour4 | binary | 18 bytes | 第4路颜色/亮度槽位与定时曲线数据 | B* |
| 7 | colour5 | binary | 18 bytes | 第5路颜色/亮度槽位与定时曲线数据 | B* |
| 8 | colour6 | binary | 18 bytes | 第6路颜色/亮度槽位与定时曲线数据 | B* |
| 9 | colour7 | binary | 18 bytes | 第7路颜色/亮度槽位与定时曲线数据 | B* |
| 10 | colour8 | binary | 18 bytes | 第8路颜色/亮度槽位与定时曲线数据 | B* |
| 11 | nodeNum | uint8 | 1 byte | 曲线定时节点数量，0~12 | B |
| 12 | nodeTime1 | uint16 | 2 bytes | 第1个定时节点，分钟数 0~1440 | B |
| 13 | nodeTime2 | uint16 | 2 bytes | 第2个定时节点，分钟数 0~1440 | B |
| 14 | nodeTime3 | uint16 | 2 bytes | 第3个定时节点，分钟数 0~1440 | B |
| 15 | nodeTime4 | uint16 | 2 bytes | 第4个定时节点，分钟数 0~1440 | B |
| 16 | nodeTime5 | uint16 | 2 bytes | 第5个定时节点，分钟数 0~1440 | B |
| 17 | nodeTime6 | uint16 | 2 bytes | 第6个定时节点，分钟数 0~1440 | B |
| 18 | nodeTime7 | uint16 | 2 bytes | 第7个定时节点，分钟数 0~1440 | B |
| 19 | nodeTime8 | uint16 | 2 bytes | 第8个定时节点，分钟数 0~1440 | B |
| 20 | nodeTime9 | uint16 | 2 bytes | 第9个定时节点，分钟数 0~1440 | B |
| 21 | nodeTime10 | uint16 | 2 bytes | 第10个定时节点，分钟数 0~1440 | B |
| 22 | nodeTime11 | uint16 | 2 bytes | 第11个定时节点，分钟数 0~1440 | B |
| 23 | nodeTime12 | uint16 | 2 bytes | 第12个定时节点，分钟数 0~1440 | B |
| 24 | mode | uint8 | 1 byte | 业务模式 1~20；线值 = 业务值-1 | B |
| 25 | timestamp | uint32 | 4 bytes | 设备时间同步 | B |
| 26 | cycleDate | binary | 7 bytes | 曲线重复日 + 独立定时开关复合位域 | B* |
| 27 | deviceType | uint8 | 1 byte | 设备类型；线值 = 业务值-1 | B |
| 28 | remark1 | uint8 | 1 byte | 定时切换方式：1跳变、2渐变 | B |
| 29 | remark2 | uint8 | 1 byte | 上下文/操作选择器，已观察 1/2/3 | B/D |
| 30 | remark3 | binary | 10 bytes | 实时预览/临时调光结构 | B* |
| 31 | mesh | bool | 1 bit | 群控开关 | B |
| 32 | remark4 | bool | 1 bit | 独立“定时开关”使能 | B |
| 33 | remark5 | uint8 | 1 byte | 未表征 | B/D |
| 34 | remark6 | uint8 | 1 byte | 未表征 | B/D |

## 6. 基础控制协议
### 6.1 电源 onOff
小程序按钮直接调用 `sendCmdLimit({onOff: ...})`。以下两帧已经由源码生成规则推导，并与 Android 日志中两次 22-byte ATT PDU（3-byte ATT + 19-byte Value）交叉吻合。
关灯：
```text
00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 00
```
开灯：
```text
00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 01
```
### 6.2 设备类型与通道映射
| haveColour / 类型通道数 | 通道顺序 |
| --- | --- |
| 1 | W |
| 2 | Y, W |
| 3 | R, G, B |
| 4 | R, G, B, W |
| 6 | R, G, B, W, C, P |
| 8 | R, G, DB, LB, W, C, UV, VI |

waterLight UI 的设备类型选择表为 `[1,2,3,4,6,8]`；修改设备类型时会同时写入 `deviceType` 与对应 `haveColour`。对于 6/8 路设备，源码存在通道映射，但当前产品配置未提供同等完整的内置 scene preset 表。
## 7. 实时调光 / 手动预览：remark3
`remark3` 是一个 10-byte 临时控制结构，在手动调色、曲线节点预览和预览动画中反复使用。
```text
remark3[0] = 1        # 临时/预览控制有效（语义由行为推定）
remark3[1] = haveColour
remark3[2] = CH1 亮度 0..100
remark3[3] = CH2
...
remark3[9] = CH8 / padding

退出预览：remark3 = [0,0,0,0,0,0,0,0,0,0]
```
例如 RGBW 设备设置 `[25,100,90,15]`：
```text
remark3 = [1, 4, 25, 100, 90, 15, 0, 0, 0, 0]
```
业务调用通常同时带 `onOff:true`，从而确保灯处于开启状态。该协议适合 ESP32 网页的“实时滑块”控制；释放滑块后可选择继续保留临时状态，或落盘到 `colourN`/模式槽位。
## 8. 场景协议
### 8.1 场景切换
选择预置或自定义场景时，小程序调用：
```javascript
sendCmdLimit({
    mode: sceneValue,
    onOff: true,
    remark3: [0,0,0,0,0,0,0,0,0,0]
})
```
这里 `mode` 是业务值；在 GAgent payload 中会按 `addition=1` 编成 `mode-1`。清零 `remark3` 表示退出临时调光，让设备执行模式槽位。
根据 packer 推导，选择业务 `mode=7` 的控制帧长度约 30 字节，因此 BLE 会按 20 + 10 字节分片。该帧结构属于 D 级，建议首次实机测试时通过串口打印 TX/RX。
### 8.2 当前产品配置的内置场景
实际运行时优先使用产品配置 `lightConfig`；它覆盖代码中的 fallback 场景。下表基于本次 wxapkg 中提取到的产品配置。
| deviceType | 类型 | mode | 场景名 | 通道亮度 % |
| --- | --- | --- | --- | --- |
| 1 | w | 2 | 5% | 5 |
| 1 | w | 3 | 15% | 15 |
| 1 | w | 4 | 30% | 30 |
| 1 | w | 5 | 60% | 60 |
| 1 | w | 6 | 80% | 80 |
| 1 | w | 7 | 100% | 100 |
| 2 | YW | 2 | Y | 100, 0 |
| 2 | YW | 3 | W | 0, 100 |
| 2 | YW | 4 | YW | 100, 100 |
| 2 | YW | 5 | 日出 | 5, 0 |
| 2 | YW | 6 | 日落 | 4, 2 |
| 2 | YW | 7 | 白天 | 20, 100 |
| 2 | YW | 8 | 多云 | 3, 10 |
| 2 | YW | 9 | 中午 | 100, 100 |
| 2 | YW | 10 | 夜间 | 3, 3 |
| 3 | RGB | 2 | 绿草 | 40, 100, 90 |
| 3 | RGB | 3 | 红草 | 80, 75, 100 |
| 3 | RGB | 4 | 金鱼 | 95, 75, 100 |
| 3 | RGB | 5 | 红龙 | 80, 60, 100 |
| 3 | RGB | 6 | 海洋 | 5, 65, 100 |
| 3 | RGB | 7 | 珊瑚 | 20, 20, 100 |
| 3 | RGB | 8 | 正白 | 65, 85, 100 |
| 3 | RGB | 9 | 自然 | 65, 95, 100 |
| 3 | RGB | 10 | 夕阳 | 100, 75, 65 |
| 4 | RGBW | 2 | 绿草 | 25, 100, 90, 15 |
| 4 | RGBW | 3 | 红草 | 45, 100, 100, 15 |
| 4 | RGBW | 4 | 金鱼 | 80, 60, 100, 15 |
| 4 | RGBW | 5 | 红龙 | 100, 80, 100, 15 |
| 4 | RGBW | 6 | 海洋 | 21, 21, 100, 10 |
| 4 | RGBW | 7 | 珊瑚 | 5, 10, 100, 10 |

### 8.3 自定义场景
自定义场景名称与模式映射保存在小程序本地 `<MAC>sceneMap`，不是灯端的文本元数据。灯端实际持有的是模式槽位及各 `colourN` 的 18-byte 数据。
源码会寻找空闲 mode，并在 mode > 14 时提示“已超过可创建的数量”。因此 UI 的自定义场景槽位上限是 14。不同 deviceType 已占用的默认 mode 数量不同，ESP32 若实现自定义场景，应先读取当前状态/已有模式，避免覆盖。
编辑自定义场景时观察到 `remark2:2`；重置场景/颜色队列时观察到 `remark2:3`。`remark2` 的精确固件语义尚未完全表征，当前只应按已观察流程复现。
## 9. colour1 ~ colour8：模式槽位与定时曲线
每个 `colourN` 在源码中都作为固定 **18-byte** 数组处理。它具有双重用途：
1. 非定时/静态模式下，源码使用 `colourN[mode-2]` 取得该模式对应的通道亮度；修改当前模式时也会写回该下标。
2. 曲线定时模式保存时，源码将前 `nodeNum` 个字节替换为各定时节点的亮度，剩余 `nodeNum..17` 保留原设备数组。
因此实现定时写入时必须 **读取并保留 colourN 尾部**，不能简单用 18 个 0 覆盖，否则可能破坏其他模式槽位。该复用方式是源码直接行为；设备固件内部如何进一步解释这 18 个槽位仍需实机验证。
## 10. 曲线定时器（Timer Curve）
### 10.1 进入/退出
```text
进入定时：sendCmd({mode: 1})
退出/回落：sendCmd({mode: 2})
手动颜色页：mode = 19, remark2 = 2
```
注意 `mode` 为业务值，线路 raw 值减 1。
### 10.2 保存曲线时的字段组合
```text
mode       = 1
nodeNum    = 节点数量，最大 12
nodeTime1..12 = HH*60 + MM
colour1..N = [节点亮度...] + 原数组尾部
cycleDate  = 保留原字节，仅更新每个 weekday byte 的 bit0
timestamp  = 当前时间
remark1    = 1 跳变 / 2 渐变
remark3    = 10 个 0
remark4    = false
```
`nodeTimeN` 是一天内分钟数。例如 08:00→480，13:30→810，23:59→1439。
保存定时曲线时，小程序明确把 `remark4=false`，因此曲线定时与下面的独立“定时开关”在 UI 上被设计成互斥/切换式使用。
### 10.3 重复星期
`cycleDate[0..6]` 对应周一到周日。曲线定时重复使用每个字节的 **bit0 (LSB)**：1=当天重复，0=不重复。更新时源码只修改 bit0，其余位保持不变。
### 10.4 跳变/渐变
| remark1 | UI 名称 | 行为 |
| --- | --- | --- |
| 1 | 跳变 | 到节点时间直接切换到目标亮度 |
| 2 | 渐变 | 节点之间平滑过渡；具体插值由灯固件执行 |

### 10.5 小程序内置定时档案
这些是 UI 内置模板，加载后仍要通过上述保存流程下发到设备。
#### deviceType 1
**日出日落**
```text
times = ["08:00", "09:00", "10:00", "11:00", "12:00", "13:30", "14:30", "15:30", "16:30", "18:00", "23:59"]
channels = [[5, 30, 60, 85, 100, 85, 65, 50, 30, 5, 0]]
```
**日出日落2**
```text
times = ["08:00", "12:00", "20:00"]
channels = [[0, 100, 0]]
```
#### deviceType 2
**日出日落**
```text
times = ["08:00", "09:00", "10:00", "11:00", "12:00", "13:30", "14:30", "15:30", "16:30", "18:00", "23:59"]
channels = [[5, 30, 60, 85, 100, 90, 65, 50, 10, 3, 0], [3, 10, 50, 85, 100, 80, 65, 50, 30, 5, 0]]
```
**日出日落2**
```text
times = ["08:00", "12:00", "20:00"]
channels = [[0, 100, 0], [0, 100, 0]]
```
#### deviceType 3
**自然光循环模式**
```text
times = ["06:00", "08:00", "10:00", "12:00", "14:00", "16:00", "18:00", "20:00", "22:00", "23:59"]
channels = [[0, 100, 100, 100, 100, 100, 100, 10, 0, 0], [0, 8, 4, 0, 100, 80, 6, 20, 0, 0], [0, 0, 0, 0, 100, 80, 0, 100, 5, 0]]
```
**简易循环模式**
```text
times = ["08:00", "09:00", "17:00", "18:00", "19:00", "20:00", "22:00"]
channels = [[0, 100, 100, 0, 0, 0, 0], [0, 100, 100, 50, 0, 0, 0], [0, 100, 100, 100, 50, 5, 0]]
```
**日出日落**
```text
times = ["08:00", "12:00", "20:00"]
channels = [[0, 100, 0], [0, 100, 0], [0, 100, 0]]
```
#### deviceType 4
**自然光循环模式**
```text
times = ["06:00", "08:00", "10:00", "12:00", "14:00", "16:00", "18:00", "20:00", "22:00", "23:59"]
channels = [[0, 100, 100, 100, 100, 100, 100, 10, 0, 0], [0, 8, 4, 0, 100, 80, 6, 20, 0, 0], [0, 0, 0, 0, 100, 80, 0, 100, 5, 0], [0, 2, 50, 100, 100, 50, 1, 2, 0, 0]]
```
**简易循环模式**
```text
times = ["08:00", "09:00", "17:00", "18:00", "19:00", "20:00", "22:00"]
channels = [[0, 100, 100, 0, 0, 0, 0], [0, 100, 100, 50, 0, 0, 0], [0, 100, 100, 100, 50, 5, 0], [0, 100, 100, 0, 0, 0, 0]]
```
## 11. 独立“定时开关”协议
该功能与曲线定时不同：它只定义每天的开灯/关灯时间、星期选择，并由 `remark4` 控制使能。数据仍复用 `cycleDate` 7-byte 数组。
### 11.1 cycleDate 位布局
| 字节 | bit7 (MSB) | bits6..1 | bit0 (LSB) |
| --- | --- | --- | --- |
| byte0 / 周一 | 独立定时周一使能 | 开始小时：使用 bits5..1，范围 0..23；bit6 保留 | 曲线定时周一重复 |
| byte1 / 周二 | 独立定时周二使能 | 开始分钟：bits6..1，范围 0..59 | 曲线定时周二重复 |
| byte2 / 周三 | 独立定时周三使能 | 结束小时：bits5..1；bit6 保留 | 曲线定时周三重复 |
| byte3 / 周四 | 独立定时周四使能 | 结束分钟：bits6..1 | 曲线定时周四重复 |
| byte4 / 周五 | 独立定时周五使能 | 未表征/保留 | 曲线定时周五重复 |
| byte5 / 周六 | 独立定时周六使能 | 未表征/保留 | 曲线定时周六重复 |
| byte6 / 周日 | 独立定时周日使能 | 未表征/保留 | 曲线定时周日重复 |

读取：`startH=(byte0>>1)&31`，`startM=(byte1>>1)&63`，`endH=(byte2>>1)&31`，`endM=(byte3>>1)&63`。星期使能检查每个字节的最高位。
写入时必须像小程序一样 **先复制设备当前 cycleDate，再只替换相关 bit**，否则会破坏曲线定时的 bit0。
例如“周一到周五 08:00~20:00”，若假设原 cycleDate 其余位全 0，则独立定时部分可形成：
```text
90 80 A8 80 80 00 00
```
真实控制应发送 `{remark4:true, cycleDate:[...]}`；关闭只需 `{remark4:false}`。示例没有保留原曲线 bit0，因此仅用于解释位布局，不建议直接写入生产设备。
## 12. 时间同步 timestamp
设备首次加入时，小程序下发 `timestamp` 并初始化 `cycleDate=[1,1,1,1,1,1,1]`；后续连接也会更新时间。
源码的时间函数不是简单写死本地时间，而是：
```text
timestamp = unix_seconds + 60 * utcOffsetMinutes - 28800
```
在中国标准时间 UTC+8 下，`utcOffsetMinutes=480`，所以结果恰好等于标准 Unix 秒。若 ESP32 运行在其他时区，要么复现该公式，要么明确把 RTC/SNTP 设为 UTC+8 语义。当前项目只有开放 SoftAP，没有上游互联网，因此要实现可靠定时，建议让网页提交浏览器时间，或增加 STA+SNTP。
## 13. 群控 mesh 与其他 remark 字段
| 字段 | 已观察语义 | 说明 |
| --- | --- | --- |
| mesh | 群控开关 | 更多页面直接 `sendCmd({mesh: !current})`。 |
| remark1 | 定时跳变/渐变 | 1=跳变，2=渐变。 |
| remark2 | 上下文/操作选择器 | 1 常见于定时页上下文；2 常见于场景/手动模式；3 用于重置场景/颜色队列。精确固件枚举名称未知。 |
| remark3 | 10-byte 临时调光/预览 | [1,haveColour,ch...] 开启预览；全 0 清除。 |
| remark4 | 独立定时开关使能 | true 开启，false 关闭。 |
| remark5/remark6 | 未知 | 产品配置声明为 writable uint8，但当前 waterLight 业务代码未找到明确用途。 |

## 14. 当前 ESP32 工程实现状态
| 能力 | 当前固件 | 协议解析状态 | 备注 |
| --- | --- | --- | --- |
| 开放 SoftAP `CoralLight-ESP32` | 已实现 | - | 无密码，默认 192.168.4.1 |
| HTTP 80 网页 | 已实现 | - | 状态、开关、重连、Raw HEX |
| BLE 自动连接 | 已实现 | A/B | 目标 XPG-GAgent-YOUR_DEVICE_ID |
| ABF0/ABF7 + Notify | 已实现 | A/B | 流式收包 |
| Bind/Login | 已实现 | B | 0006~0009 |
| 开/关 | 已实现 | C | 等待首次目标硬件确认 |
| 0094 完整数据点解码 | 仅打印 CMD | B | 建议下一版实现状态模型 |
| 实时调光 remark3 | 未封装 | B | 协议已明确 |
| 预置/自定义场景 | 未封装 | B/D | 场景表与 mode 流程已明确 |
| 曲线定时 | 未封装 | B | 字段组合已明确，colour 尾部需保留 |
| 独立定时开关 | 未封装 | B | cycleDate 位布局已明确 |
| 时间同步 | 未封装 | B | 需要可靠时间源 |
| 群控 mesh | 未封装 | B | 简单 bool 数据点 |

### 14.1 当前 HTTP API
| 方法 | 路径 | 功能 |
| --- | --- | --- |
| GET | / | 控制网页 |
| GET | /api/status | BLE/会话状态 JSON |
| POST | /api/power?state=on\|off | 开关灯 |
| POST | /api/raw?hex=... | 发送原始 GAgent/BLE HEX |
| POST | /api/reconnect | 强制重新连接 |

### 14.2 当前串口命令
```text
on
off
status
reconnect
raw 0000000303000006
help
```
## 15. 建议的下一版固件接口
建议先实现通用 `gagent_build_datapoints()`，而不是为每一个功能硬编码 HEX。这样场景、定时、群控都复用同一套 mask/类型编码器。
```c
esp_err_t coral_set_live_channels(const uint8_t *ch, size_t n);
esp_err_t coral_set_scene(uint8_t mode);
esp_err_t coral_set_mesh(bool enabled);
esp_err_t coral_sync_time(uint32_t timestamp);
esp_err_t coral_set_daily_switch(...);
esp_err_t coral_set_curve_timer(const coral_timer_t *timer);
```
建议新增 REST API：`/api/live`、`/api/scene`、`/api/timer/curve`、`/api/timer/switch`、`/api/time`、`/api/mesh`。这些属于设计建议，不是当前工程已经存在的端点。
## 16. 实施注意事项
1. **单 Central 限制**：微信与 ESP32 不应同时占用 BLE 连接。测试时退出小程序或断开它。
2. **先登录再控制**：除 Raw 调试外，业务控制应等待 Bind/Login 成功。
3. **分片**：发送超过 20 bytes 必须按小程序习惯切片；接收需流式重组。
4. **读改写**：`colourN` 与 `cycleDate` 都存在复用位/槽位，写定时前应先拥有最新 0094 状态，做 read-modify-write。
5. **模式 addition**：不要把业务 mode 直接当线值；通用 packer会自动减 1。
6. **开放 AP 安全性**：当前 SoftAP 无密码是按测试需求设计。部署到长期运行环境时应增加 WPA2/WPA3 密码或关闭 Raw HEX 接口。
7. **时间源**：AP-only 模式无法自动 SNTP；定时功能上线前必须设计时钟同步。
## 17. Docker ESP-IDF 使用
```bash
# 编译（默认 esp32）
./build.sh

# 指定目标
./build.sh esp32c3
./build.sh esp32s3

# 指定串口刷机并 monitor
./flash.sh /dev/ttyUSB0

# 仅刷机
./flash.sh /dev/ttyUSB0 flash

# 仅 monitor
./monitor.sh /dev/ttyUSB0

# 固定 IDF 镜像
IDF_DOCKER_IMAGE=espressif/idf:release-v5.5 ./build.sh

# 修改烧录波特率
FLASH_BAUD=921600 ./flash.sh /dev/ttyUSB0
```
## 18. 验证顺序
推荐按以下顺序逐层实测，每一步保留串口 TX/RX：
1. BLE 连接并到 READY；2. 开/关；3. `remark3` 单通道实时调光；4. `mode` 场景切换；5. `mesh`；6. 时间同步；7. 独立定时开关；8. 三节点曲线定时；9. 多通道/12 节点压力测试。
如果某项失败，优先对比小程序实际数据点调用与 ESP32 生成的 0093 frame，而不是重新从 BLE UUID 层开始排查。
## 19. 逆向来源与边界
本技术文档的主要来源：
- Android 蓝牙栈日志 `bluetooth_20260809_192657_25350.log`；
- 微信小程序主包与 `com.gizwits.wx.suodi.waterLight` 分包；
- 机智云小程序通用 datapoint pack/unpack SDK；
- 提取的产品配置 `waterlight_product.json`；
- 当前 ESP32 工程 `coral_light_esp32/`。
尚未完成的部分包括：目标灯上对所有场景/定时组合的逐帧实机确认、0094 全数据点解码、remark2/5/6 的固件级完整语义、6/8 路设备的产品特定内置场景表，以及模块 OTA 协议。
## 附录 A：几个常用 mask
| DP ID | 名称 | 5-byte mask |
| --- | --- | --- |
| 1 | onOff | 00 00 00 00 01 |
| 3 | colour1 | 00 00 00 00 04 |
| 10 | colour8 | 00 00 00 02 00 |
| 24 | mode | 00 00 80 00 00 |
| 25 | timestamp | 00 01 00 00 00 |
| 26 | cycleDate | 00 02 00 00 00 |
| 30 | remark3 | 00 20 00 00 00 |
| 31 | mesh | 00 40 00 00 00 |
| 32 | remark4 | 00 80 00 00 00 |

## 附录 B：当前项目目录
```text
coral_light_esp32/
├── CMakeLists.txt
├── README.md
├── PROTOCOL_NOTES.md
├── TECHNICAL_DOCUMENT.md
├── build.sh
├── docker-idf.sh
├── flash.sh
├── monitor.sh
├── sdkconfig.defaults
├── main/
│   ├── app_wifi.c/.h
│   ├── coral_ble.c/.h
│   ├── gagent_protocol.c/.h
│   ├── web_ui.c/.h
│   └── main.c
└── tools/frame_check.py
```
