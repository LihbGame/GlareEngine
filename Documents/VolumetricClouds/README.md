# 通用体积云

GameDemo 的 Ocean 和 Terrain 默认开启。其他光栅场景在场景对象面板中展开 **Volumetric clouds**，勾选 **Enabled**，同时保持天空可见。每个场景有自己的天气、模拟时间与历史缓冲。云层不依赖海洋网格、波谱或海洋常量。

![地形与体积云](Terrain.png)

![海面、云层与逆光](Ocean.png)

截图来自 RenderDoc 的 HDR 场景颜色目标，未经过最终后处理。PNG 无法保留完整高光范围。

## 调节画面

| 控件 | 用途 |
| --- | --- |
| Coverage / Density | 分别调整云团占据范围与单位距离消光。观察逆光时先调覆盖率，再调密度。 |
| Base altitude / Thickness | 世界坐标以米为单位，Y 轴向上。默认云底 1500 m，厚度上限 3000 m。天气场决定局部云顶。 |
| Erosion / Rain | 分别控制边缘侵蚀、湿云的消光与变暗。Rain 不生成雨滴。 |
| Wind speed / Wind bearing | 云层风场独立于水面风场。风速改变时从已有位移继续积分。 |
| Haze | 调整云体空气透视。 |
| Cloud steps | 主视图最大步数，默认 160，范围 64 至 256。仰视路径较短，实际使用步数随路径长度变化。 |
| Pause / Reset clouds | 单独暂停云层或恢复默认形态、位移和时间。暂停时仍允许相机移动和时域收敛。 |

## 接入与合成

场景初始化时调用 `scene->EnableVolumetricClouds();`。传入 `false` 可恢复原场景天空，海洋回退到无云解析天空。通用入口位于 `GraphicEffects/VolumetricClouds`，着色器位于 `Shaders/VolumetricClouds`。

- 普通场景使用首个方向光，方向取反并归一化，按室外预设的光强标定。合成时用解析天空替换背景，保留原场景 IBL 烘焙。海洋传入自身的太阳方向和强度，并请求反射与云影。
- `CloudNoiseCS` 首次启用时生成 128³ 周期 Perlin-Worley 噪声和 512² 天气图。采用现有 ColorBuffer 的纹理数组，显式插值相邻切片。低频云形、天气覆盖、云型高度剖面、卷曲扰动和高频侵蚀共用这一组数据。
- `CloudTraceCS` 根据逆视投影恢复射线，求与球壳相交的最近区间，按距离增加步长。遇到空样本跳过光照，剩余透射率小于 0.004 时终止。每个有效样本最多向太阳锥形采样 8 次，使用双瓣 HG 相函数、粉糖效应和两个额外散射阶次。RGB 累积预乘辐亮度，A 保存剩余透射率。
- 主视图按当前渲染分辨率逐像素行进，开启超分辨率时以超分前的分辨率为准。空间使用交错梯度噪声，时间用黄金比例序列偏移。以可见性加权距离估算云体位置，补偿风位移后投到上一帧。透射率变化过大时拒绝历史，并限制高光历史范围。切换场景、调整参数或改变分辨率时重建历史。
- `CloudSkyPS` 直接读取同一像素的云辐亮度与透射率。单采样模式下，计算着色器先读场景深度，跳过位于云前的表面。穿入云层的几何按实际距离截断射线，再用预乘混合合成。MSAA 模式下仅在远平面深度通过的样本绘制天空。
- `CloudEnvironmentCS` 只为需要环境光照贴图的调用方执行。384² 上半球立体投影覆盖屏幕外反射，另有覆盖相机周围 16 km 的地面太阳透射率图。海面以 t7、t8 读取，分别用于反射和直射光遮挡。地形与其他材质尚未接入地面云影。

## 大气与色带

CloudAtmosphere.hlsli 使用以千米为单位的球形大气，分开计算分子瑞利散射与气溶胶米氏散射，尺度高度分别为 8 km 和 1.2 km。太阳光路用曲率修正的光学柱近似，主天空沿视线分 16 段积分，米氏相函数用 Cornette-Shanks 近似。云前空气按可见性加权距离再积分。云内水滴相函数单独计算。晴空高阶散射用经验环境项近似，未做完整的光谱 Mie 求解或高阶大气查找表。可对照 [Hillaire 2020](https://doi.org/10.1111/cgf.14050)。

主颜色、后处理和升频输出在设备支持两种所需的 typed UAV 读取时使用 RGBA16F。引擎的旧路径保留 R11G11B10。泛光和 IBL 立方体保持原有紧凑格式。HDR 和 SDR 输出均在写入 10 位交换链前添加半个码值范围的空间抖动。颜色格式和显示抖动属于引擎共享路径，对其他场景也生效。

全分辨率历史每像素占用两组 RGBA16F，在 2986 × 1692 时合计约 77 MiB，每个已启用过的场景单独持有。相同分辨率下主视图射线数是每轴半分辨率的四倍。可调整 Cloud steps 控制成本。

## 技术依据与范围

- 用户提供的 [Real-Time Volumetric Clouds](https://app.notion.com/p/b9b67b4580464e6e9f5df1f7257b88ec) 与 [Volumetric Clouds Optimization](https://app.notion.com/p/42602a57715144a18a7d9bb747793eb9) 是建模和优化起点。低频主体、侵蚀与太阳锥采样参考 [Schneider 2015](https://www.guerrilla-games.com/read/the-real-time-volumetric-cloudscapes-of-horizon-zero-dawn)。
- 散射方向约定参照 [PBRT 相函数](https://pbr-book.org/4ed/Volume_Scattering/Phase_Functions)。多阶近似参照 [Wrenninge 等](https://history.siggraph.org/wp-content/uploads/2022/10/2015-Talks-Wrenninge_Art-Directable-Multiple-Volumetric-Scattering.pdf) 和 [Frostbite 的天空与云](https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/s2016-pbs-frostbite-sky-clouds-new.pdf)。高阶项采用经验权重，未做路径追踪标定。
- 对照 [Epic 体积云组件](https://dev.epicgames.com/documentation/unreal-engine/volumetric-cloud-component-in-unreal-engine) 和 [体积材质](https://dev.epicgames.com/documentation/unreal-engine/volumetric-cloud-material-in-unreal-engine?application_version=5.9) 的采样、阴影与多重散射控制。本地查看 UE 5.4.4 的 VolumetricCloud.usf、VolumetricRenderTarget.usf 和 2024 年的 ue5-main 快照。未获得 UE 5.9 完整源码。
- 参考 [Nubis³](https://www.guerrilla-games.com/read/nubis-cubed) 对密集体素细节和光采样开销的讨论，采用小体纹理复用、边缘细节分级和独立反射预算。未引入压缩距离场、流体模拟或动态分辨率。当前是单球壳实时近似，主要面向室外光栅场景，不接管纯 DXR 管线。

## 验收

在项目根目录执行 `cmake --build build --config Debug` 和 `cmake --build build --config Release`。检查五个 Cloud 着色器入口是否生成编译头。场景完整加载后再抓帧，检查云历史、合成深度、屏幕外反射和地面透射率。

地形抓帧的 HDR 目标与两张历史缓冲均为 2986 × 1692 的 RGBA16F。云合成前后，山体像素 (1500, 1340) 的 RGB 均为 (0.45728, 0.42651, 0.39258)，天空像素 (1500, 508) 从 (0.07404, 0.08691, 0.10577) 变为 (0.31616, 0.41333, 0.55957)。

在合成后的晴空区域，x = 760、y = 42 至 73 的 32 个连续像素中，蓝色通道落在 0.52979 至 0.54443，保留 31 个值。在该范围内按 R11G11B10 的蓝色通道步距 1/64 对同一组数据重新量化，只能保留 2 个值。这项测试针对场景颜色精度，不代表显示器输出测量。未覆盖穿云飞行、快速转向或所有抗锯齿模式。
