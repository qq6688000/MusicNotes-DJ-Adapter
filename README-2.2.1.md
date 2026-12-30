# MusicNotes 2.2.1 修复说明

本次针对“换什么歌都像同一个频率跳动”修复音频接收和动画驱动。未连接 iPhone，安装包为待真机验证版本。

## 已确认的原因

2.2.0 客户端与同包服务端存在三处不匹配：

1. 请求头 sequence 始终为 0，而 RequestPolicy.h 明确拒绝 sequence == 0。
2. Subscribe 发送 graceSeconds == 15，而服务端仅接受 0 或 10。15 秒实际上是客户端租约超时时长，并非此参数的可选值。
3. CFSocket 注册 kCFSocketReadCallBack，却把回调 data 当成 CFDataRef。可读回调不提供该数据包；应使用 kCFSocketDataCallBack。

客户端收不到频谱时，旧版会转入固定时钟的模拟动画，产生“每首歌一个频率”的现象。本机原版回归测试分别复现以上三项失败。

## 修改内容

- 修复递增请求序号、服务端实例识别、订阅参数和 UDP 数据回调；频谱请求率从 24 Hz 调整为 60 Hz。
- 暂停或隐藏时取消订阅并清空旧帧，重新连接使用新会话；续订允许服务端重启。
- 校验发送端口、会话、包长、频谱格式和帧序号，忽略重复、过期流和非法数值。
- 六种样式全部使用真实频段；去除标题哈希变速、固定节拍时钟和自动模拟回退。静音或断连时逐渐归零。
- 圆环脉冲使用低频和响度相对变化，使持续低音不再把呼吸幅度固定在最大值。它是音频重音响应，不是 BPM 预测。
- 动画平滑按显示帧时长计算，减少不同屏幕刷新率造成的差异。
- 修复波浪线最后一个采样点读取 bands[64] 的越界；最大索引现在为 63。
- 设置页显示真实频谱、静音、暂停或等待连接。
- 保留系统混音采集服务原有逻辑及实时线程约束；未改变服务端协议。

## 安装与验证

只安装与越狱环境对应的一个包：

- RootHide：MusicNotes_2.2.1_roothide_iphoneos-arm64e.deb，安装到 Library/。
- 普通 Rootless：MusicNotes_2.2.1_rootless_iphoneos-arm64.deb，安装到 /var/jb/Library/。

两个包都内含 arm64 + arm64e 二进制、音频服务和设置页，不用另装服务。安装脚本不会自动重启进程。

安装完成后，通过越狱工具重启用户空间，让 SpringBoard 和 mediaserverd 都加载新版本；只注销 SpringBoard 不一定会加载音频服务。保持越狱环境，再到主屏幕或锁屏观察。

播放音乐后打开设置 → MusicNotes，音频源应显示“真实音乐频谱（已连接）”。分别测试舒缓音乐和鼓点明显的音乐，再测试暂停、切歌、扬声器与蓝牙切换。采集的是系统混音，同时播放的提示音等也会参与频谱。

如果仍然显示“未收到真实音频”，请保留客户端 musicnotes.log 和服务端 audiosnapshotserver.log，以确认 mediaserverd 注入、混音单元和输出路由。设置页可以查看客户端日志。不要用模拟节拍是否在动来判断采集是否成功。

## 已执行的验证

- 21 项客户端测试：使用实际生产客户端，在 macOS CFRunLoop 上通过本地 UDP 传输特征包；覆盖订阅、续订、接收、重复帧、会话、来源端口、异常数值、静音、过期、重连、服务端重启、取消订阅和节奏响应。使用 AddressSanitizer 与 UndefinedBehaviorSanitizer。
- 原有 5 组服务端测试：协议、Accelerate DSP、帧率策略、活动源令牌、音频活动门限全部通过。
- 实际输入 60 次/分钟与 120 次/分钟的数值重音序列，在 8 秒测试中分别产生 8 次和 16 次视觉脉冲。没有生成或播放音乐。
- UI、设置页、音频服务均通过 arm64 / arm64e 编译；检查三个二进制的现代 dyld 指令和无加载时 substrate/roothide 依赖。
- 安装包已检查架构、布局、版本与执行权限。

尚未验证：真实 iPhone 上的 mediaserverd 注入、各播放器与蓝牙路由兼容性、实际延迟、长期稳定性和电量消耗。本机测试不等于真机播放测试。

## 开发命令

macOS + Xcode + Theos（含 iPhoneOS16.5 SDK、rootless 模块、ldid）以及 dpkg-deb：

    python3 MusicNotes/Tests/run-host-tests.py
    make -C AudioSnapshotServer2/Tests clean test
    python3 scripts/build-2.2.1.py --output packages

新增构建脚本会从自身位置定位源码，构建并检查二进制，然后合并为两个包。原版 scripts/package-musicnotes-2.2.0.sh 仅作为历史文件保留，不适用于本次 2.2.1 构建。
