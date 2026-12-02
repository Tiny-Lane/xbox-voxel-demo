# 2026-12-02 验证记录

结果目录：`results/20261202-111640-355`。实际运行使用 10:43 部署的 d3d12_xs.dll，SHA256 `db0a656deffa0bb3dcc0c6c24a1b8fbb621264615f47abd33804c26acf7693e9`。源码 HEAD 已移动到 645203c，且存在其他未提交修改，不能把部署 DLL 测试结果归于当前 HEAD。没有修改主仓库生产代码。

GDKX 261000 VS/PS/CS 转译 3/3，DXIL validation failure 0，PCSH 13876 bytes。两端成功渲染 60 帧。Compute 和 Graphics 离线 host prewarm 返回 0；本次 cold 后观察到 1 个 graphics replay target 被预热并缓存命中；warm 后目录共有 2 个 GPR，不宣称覆盖所有可能 PSO。

| 数据 | PC | Xbox cold | Xbox warm |
|---|---:|---:|---:|
| setup ms |249.263|357.363|282.509|
| frame 0 total ms |2.019|265.991|190.129|
| median ms |0.132|0.279|0.291|
| p95 ms |0.161|0.307|0.449|
| record avg ms |0.016|0.137|0.141|
| submit+wait avg ms |0.120|0.150|0.201|
| pattern bad / 1024 |0|0|0|
| non-sky pixels |147091|147091|147091|

RGB 518400 像素：PC 对 cold/warm 均 518398 完全相同，2 个不同，1 个最大通道误差大于 10，峰值 56，MAE 0.0000675154/255；cold/warm 完全一致。不同像素的原因未确认，不定性为渲染缺陷。帧 0 尽管预热仍高达 190 ms，且稳态 recording 平均约原生 8.8 倍。需要阶段计时确定是何处，不能由此证明特定函数的耗时或推广到原游戏。

## 独立复现的兼容失败（部署 DLL）

1. DEVICE-DEFAULT: `XBOX_DEFAULT_DEVICE hr=0x80070057 version=0x00020004`。官方 GDKX `D3D12XBOX_DEFAULT_SIZE_BYTES` 是 UINT(-1)，用作设备队列/图形与 Compute scratch 默认尺寸；合法显式 4/16/16 MiB 值通过。源码证据 `core/d3d12_xs_exports.cpp:661-705` ValidateAndNormalizeCreateParams 直接以范围/对齐校验拒绝 sentinel。`d3d12_xs_abi.h:92` 布局也需核对 SDK，但布局实际影响未验证，不另立缺陷。复现保留在当前 main.cpp。
2. LIST-RESET: `results/20261202-110751-102`，普通 GDKX CreateCommandList flags=0 创建成功，首次 Reset 冷/热均 C0000005，D3D12Core.dll+0x383A1；原始 exe rva 0x4442 调用 Reset vtable+0x50。源码 `core/d3d12_xs_device.cpp:1051-1112` flags=0 未选择 Scarlett list wrapper，原生列表在 Reset 收到包装 allocator。改用官方 CreateCommandListX 的 DISABLE_AUTOMATIC_KICKOFFS|ENABLE_IB_CHAINING flags 6 后该崩溃消失。修复后须直接恢复普通 SDK API 复测，而非仅依赖 flags 6。
3. CLEAR-COMMITTED: `results/20261202-111003-262`，flags 6 后，普通 committed RTV/DSV 创建成功，但首帧 Close 冷/热返回 0x887A0004，close_fail 日志记录首个失败 ClearRenderTargetView（slot 0x1A0）。源码 `core/d3d12_xs_internal.h` RecordStartupClear → WithClearViewRestoreCommon，`descriptors/descriptor_views.cpp` 拒绝不符合 tag 的 clear view；`core/d3d12_xs_device.cpp` CreateCommittedResourceWithClear 与 CreatePlacedResourceWithClear attachment 标记行为不同。placed RT/DS 资源替代后运行成功。日志未独立打印 tag rejection stage，精确失败分支仍须验证。修复后恢复 committed attachment 进行复测。

## Xbox Voxel Demo 扩展复测（同日）

使用同一份 10:43 部署 DLL，不是最新源码重编译版本。新增 XGameRuntime/XUser 本地登录与生命周期、XMem API、XG layout、独立 V1 title hook，实际回调 marker 已通过。用户 ID 和 gamertag 不输出。

| Mode | GPU 读回错误 / 1024（冷 / 热） | PC 与 Xbox 不同像素 | 冷/热帧中位数 ms |
|---|---:|---:|---:|
| standard | 0 / 0 | 2 | 0.213 / 0.211 |
| uma-buffer | 0 / 0 | 2 | 0.221 / 0.214 |
| uma-linear | 1019 / 1019 | 141265 | 0.225 / 0.223 |
| uma-tiled | 1019 / 1019 | 141265 | 0.224 / 0.218 |
| uma-tiled + explicit COMMON→UAV | 1019 / 1019 | 141265 | 0.228 / 0.212 |

前四组结果目录依次为 `20261202-112553-140`、`20261202-112557-556`、`20261202-112602-064`、`20261202-112606-566`；显式 transition 为 `20261202-112741-605`。两种 UMA texture 全部 1024 个读回值为 0（只有 5 个期望值本来为零），屏幕同样发生确定性颜色偏差。冷与热输出一致，Compute/Gfx prewarm 成功。普通纹理 + UMA buffer 对照通过。故障范围缩小为 UMA texture 的写入/采样/读回路径，而非仅 64KB_S swizzle；确切丢失环节尚未隔离，不能推断所有 UMA 纹理、CPU/GPU 同步或原游戏光照都有该错误。

新增严格 API 回归模式：`-Mode standard -ApiProbe default-device`（`20261202-112746-066`）冷/热返回 E_INVALIDARG；`standard-list`（`20261202-112748-300`）冷/热退出 0xC0000005；`committed-rt`（`20261202-112750-365`）冷/热 Close 0x887A0004。正常模式通过。所有记录目录仅在本地，不包含在 Git 仓库。

## 下一阶段测试建议（非已确认缺陷）

保持同源、可切换工作负载：先为现有每帧录制路径增加分段 CPU 时间、首帧懒 PSO 等待与 descriptor 绑定阶段计时；再加入 chunk 多 draw、大型动态描述符池、流式资源、跨队列 compute、subresource/alias、HDR、多 RT、真实图形呈现。每种增量需先确保 Windows 与 guest 的读回及视觉输出一致，再比较开销。现有 4 descriptor / 1 indirect draw 每帧不足以复现原游戏 OOM 或光照异常。
