# GlareEngine 渲染硬件接口与验证指南

## 运行方式

在 `bin/Release/GameDemo` 或 `bin/Debug/GameDemo` 下运行，以便按原有相对路径找到 `../Resource`。

| 启动参数 | 场景与渲染 | 呈现 |
| --- | --- | --- |
| 无参数或 `-dx12` | 原 GameDemo，DX12 场景、后处理和编辑器 | DXGI，保留 HDR 检测和 FSR 交换链路径 |
| `-dx12 -rhi-viewer` | 共享的 SciFiHelmet 模型、材质和相机，DX12 绘制 | DXGI |
| `-vulkan` | 同一模型和 HLSL，Vulkan 原生绘制 | Vulkan，SDR |
| `-vulkan-present` | 原 GameDemo，DX12 完成场景和 UI | 共享纹理转交 Vulkan，SDR，不支持 FSR 插帧 |

后端在启动时选择。按 Esc 或关闭窗口退出。没有 Vulkan 支持时显式请求会报错。DX12 设备沿用引擎全局命令池和描述符缓存，同一进程仅初始化一次。

**边界**　原生 Vulkan 当前覆盖带深度、贴图和索引的模型绘制。原场景的延迟渲染、地形、阴影、计算后处理、DXR、DLSS、FSR 和 ImGui 仍使用 DX12。混合模式仍要求 DX12 设备支持原场景依赖的 DXR。工程仍是 Windows x64 工程。

## 构建与回归

使用 Visual Studio 2022、C++20 和 Windows SDK。本机 Vulkan SDK 为 1.4.321.1。原生后端需要 Vulkan 1.3、动态渲染、同步 2 和 Win32 交换链。混合呈现还要求同一适配器支持 Win32 外部内存、外部信号量及时间线信号量。

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64 -DGLARE_ENABLE_VULKAN=ON
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

首次配置按 Vulkan SDK 探测结果设置默认值。只构建 DX12 时使用 `-DGLARE_ENABLE_VULKAN=OFF`。SDK 中的 DXC 生成 `build/GlareEngine/ModelViewer*.spv.h`，原有着色器规则生成 `GlareEngine/Shaders/CompiledShaders/ModelViewer*.h`。只修改共享 HLSL 时，两个目标都会重新编译。

CTest 用 `-rhi-test` 在固定相机下绘制 24 帧，第 8 帧暂停视口，确认零尺寸跳帧，再调整窗口大小并继续绘制。测试需要有图形设备和桌面的 Windows 环境。它能发现启动、提交、重建和退出故障，画面正确性需要另外检查。

## 分层与资源所有权

改造前，`GraphicsCore` 在创建 DX12 设备时直接初始化 `Display`，后者还持有交换链、后台缓冲、HDR、色调映射和帧统计。工程中大量场景和特效直接绑定 D3D12 资源、根签名和描述符。迁移以可独立验证的渲染通路为单位。

- 参考 Epic 的 [FDynamicRHI](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/RHI/FDynamicRHI) 分层，`EngineCore/RHI/DynamicRHI.h` 定义设备、资源、管线和命令上下文。公共头文件不引入 DX12 或 Vulkan SDK。具体设备通过工厂创建，逐帧命令直接记录到后端。
- `GraphicEffects/ModelViewer` 读取项目中的 glTF 模型，将基色、AO、法线、金属度和粗糙度打包到一张纹理。两个后端共享几何、顶点常量和着色器。当前管线固定为三角形列表、位置/法线/UV、32 位索引、64 字节顶点常量、线性采样及 D32 深度测试。
- `D3D12/D3D12RHI.cpp` 复用现有设备、命令队列、GraphicsContext、根签名和 PSO。旧场景通过 D3D12RHI 的原生访问接口获取颜色缓冲，Display 保留色调映射和帧统计。窗口尺寸变化、后台缓冲索引和呈现由后端管理。
- `Vulkan/VulkanRHI.cpp` 创建独立设备、交换链和动态渲染管线。两个帧槽各自持有命令缓冲、深度图、获取信号量和完成栅栏。按交换链图像分配呈现等待信号量，遵循 [Khronos 信号量复用建议](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html)。当前纹理上传同步完成，描述符池最多容纳 1024 张纹理。
- `Interop/InteropPresenter.cpp` 按 LUID 匹配物理设备。DX12 在三张共享纹理上渲染，恢复 COMMON 后通知 Vulkan。Vulkan 获取所有权，将图像复制或转换至交换链，释放所有权并通知 DX12。两边通过共享栅栏排序。额外拷贝和队列等待有性能成本。
- 调用者在释放渲染资源前等待 GPU 空闲，资源先于设备销毁。完整场景关闭时先停止热更新并排空后台加载，随后等待 GPU、清理游戏资源和设备，防止 DDS 上传仍在使用已释放的命令列表。

## 验证记录

在 RTX 3080 上等待模型显示后分别抓取第 800 帧。两条路径均提交一次 70,074 个索引的绘制，输出为 1920 × 1080，深度为 D32。Vulkan 使用负高度视口与 DX12 对齐。下图取自各自绘制事件，模型随时间旋转，两次抓取角度不同。

| DX12，事件 19 | Vulkan，事件 14 |
| --- | --- |
| ![DX12 绘制结果](D3D12.png) | ![Vulkan 绘制结果](Vulkan.png) |

Debug 和 Release 均完成全工程编译与链接，两个配置下的 DX12 和 Vulkan 测试均通过。关闭 Vulkan 并禁用 CMake 对 Vulkan 的查找后，独立 Debug 构建的 GameDemo 通过 DX12 测试，可执行文件未依赖 vulkan-1.dll。Debug 在启动约 4.7 秒后请求关闭，等待加载线程完成后退出码为 0。混合呈现缩放后，DLSS 日志确认渲染分辨率变为 1320 × 820，输出为 2640 × 1640。

完整场景单独检查地形、天空、编辑器、DLSS 初始化和窗口关闭。HDR 与 SDR 的颜色输出不同，未做逐像素比对。未逐项验收所有场景、光追、插帧或多显卡配置。

| DX12 完整场景 | DX12 渲染和 Vulkan 呈现，已调整窗口 |
| --- | --- |
| ![原场景 DXGI 呈现](SceneDX12.png) | ![混合模式缩放后画面](SceneInterop.png) |

## 后续迁移顺序

1. 将固定的材质绑定扩展为显式资源布局，支持多纹理、常量缓冲、独立采样器及离屏颜色和深度目标。先迁移普通静态网格与阴影。
2. 为多渲染目标、资源访问状态、计算管线和调度补齐两端实现，再复用原 GBuffer、光照与后处理。逐项对照 DX12 抓帧。
3. 迁移地形、编辑器与高级效果。按设备能力选择光追和超分辨率实现，在完整 Vulkan 场景回归通过前保留默认 DX12 路径。
