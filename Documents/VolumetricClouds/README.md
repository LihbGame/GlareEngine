# 通用体积云

GameDemo 的 Ocean 和 Terrain 默认开启。其他光栅场景在场景对象面板中展开 **Volumetric clouds**，勾选 **Enabled**，同时保持天空可见。每个场景有自己的天气、模拟时间与历史缓冲。云层不依赖海洋网格、波谱或海洋常量。

## 花菜型积云

在 Ocean 场景中打开 **Volumetric clouds → 3D noise → Cauliflower**。先选 **Weather → Towering cumulus**，在 **Time of Day** 选择 **Noon**，将 **Noon elevation** 设到 38°，在控制台输入 `cloudcam tower`。可以勾选 **Pause**，在 **Cauliflower** 与默认的 **Original** 之间切换。要换一组云团，点击 **New noise**，天气分布也会改变。

| 浓积云 · 上一版 Cauliflower | 浓积云 · 当前 Cauliflower |
| --- | --- |
| [![上一版浓积云](CauliflowerBefore.jpg)](CauliflowerBefore.jpg) | [![当前浓积云](CauliflowerTower.jpg)](CauliflowerTower.jpg) |
| **Scattered cumulus · `cloudcam high`** | **Cloud sea · `cloudcam sea`** |
| [![俯视成簇的散云](CauliflowerHigh.jpg)](CauliflowerHigh.jpg) | [![云海上方的起伏](CauliflowerSea.jpg)](CauliflowerSea.jpg) |
| **低角度 · Original** | **低角度 · Cauliflower** |
| [![低角度原版](OriginalLow.jpg)](OriginalLow.jpg) | [![低角度花菜型](CauliflowerLow.jpg)](CauliflowerLow.jpg) |

上排对照同一浓积云机位，另可查看 [Original 的浓积云](OriginalTower.jpg)。中排和上排的云层太阳仰角为 38°。下排使用 Fair weather、`cloudcam low` 和 10.5° 太阳仰角。截图均使用种子 0、暂停风场、160 步和 Natural 光照。RenderDoc 在场景显示超过 10 秒后抓取云合成结果，分辨率为 2986 × 1692，转为 JPEG，未经过最终色调映射。远处薄云边缘仍可见采样颗粒。

### 主体细节

| 细化前 | 细化后 |
| --- | --- |
| [![细化前局部](FloretsBefore.jpg)](FloretsBefore.jpg) | [![细化后局部](FloretsAfter.jpg)](FloretsAfter.jpg) |

上图从浓积云画面的 (840, 960) 处按原尺寸截取 900 × 515 像素。观察右下方的亮面和中间的暗部。**Body detail** 默认值 1，调高会加深小圆瓣之间的沟槽，调到 0 会关闭这层起伏。**Edge detail** 仍控制薄边细纹。

在 970 m 周期复用球簇和两档 Worley，并叠加 2120 m 周期的 A 通道。小圆瓣只在已有的积云上生长，向云底、稀薄边缘和浓密核心逐渐减弱。第二个太阳光采样点也计算附近的主体起伏，距离散射点 90 至 230 m 时逐渐淡出。启用花菜型积云后，画面稳定且云层接近不透明时，历史权重上限从 0.75 提高到 0.89。没有增加步数或纹理，附近的光照采样会多读取体噪声。

### 形状生成

[Guerrilla 的 Nubis 2017 分享](https://www.guerrilla-games.com/read/nubis-authoring-real-time-volumetric-cloudscapes-with-the-decima-engine)和 [Real-Time Volumetric Clouds 第 1.1、1.4 节](https://app.notion.com/p/b9b67b4580464e6e9f5df1f7257b88ec)介绍了低频主体、覆盖率重映射和高频侵蚀。这里在该方法基础上加入了成簇的球形结构，分别对照浓积云的侧面、散云之间的空隙和云海的顶部。

- **生成噪声**时，每个周期包含 4³ 个单元。每个单元的主球带有 8 个相交的小球，在球面上形成成组的凸起。用球体并集的距离场重映射 Perlin，写入 R。GBA 保留 8、16、32 三档反相 Worley。球体距离只在 GPU 烘焙时求值。
- **绘制云团**时，局部天气的采样周期扩大到 32 km。积云主体使用水平 10.7 km、垂直 14.3 km 的采样周期，叠加 4650 m 周期的圆瓣。在高度剖面和覆盖率生效后，再用圆瓣和 2120 m 周期的细胞噪声侵蚀表面，让密实的云顶仍然有小圆瓣。主体细节使用 970 m 周期，云缘继续复用 480 m、192 m 两档细节。
- **资源与开销**方面，沿用一张 128³ 体纹理和一张 512² 天气图。新配方在切换模式或种子时要计算球体并集。相较 Original，积云侧面也会采样大圆瓣，主视图、光照探针和反射会增加相应的采样开销。原有四种配方与默认 DDS 保留。

## 随风移动的云缘

[查看 10 秒云缘运动预览](WindErosion.mp4)。固定 Ocean 机位在 (0, 1250, 0)，看向 (1000, 1420, 120)，使用 Fair weather、Original、种子 0、160 步，风速设为 6 m/s。视频从云合成后、色调映射前的画面截取，每秒 24 帧。观察中央蓝色云隙上沿，云丝在随风移动时逐渐散开，后面的云瓣重新露出。

参考 [Real-Time Volumetric Clouds 第 1.1 至 1.4 节](https://app.notion.com/p/Real-Time-Volumetric-Clouds-b9b67b4580464e6e9f5df1f7257b88ec)。保留引擎现有的单张 128³ 体噪声配方、天气、云量和分层高度剖面，不使用噪声坐标扰动。主体采样与细节侵蚀采样复用同一张体噪声，按不同速度沿风向平移并附带轻微向上偏移，同时随高度施加风向剪切：主体沿水平风移动并附带 0.10 倍风速的向上偏移，边缘细节以 1.22 倍水平风速移动并附带 0.24 倍风速的向上偏移，云底和云顶的高度范围保持稳定。将风速设为 0 或勾选 **Pause** 均可冻结全部云层运动。

### Git 中的默认噪声图

默认预设会从 [Resource/Textures/VolumetricClouds](../../Resource/Textures/VolumetricClouds) 加载线性 RGBA8 DDS。体纹理存为二维数组，着色器在相邻切片间插值。

| 文件 | 尺寸 | 用途 |
| --- | --- | --- |
| Shape.dds | 128 × 128 × 128 | R 保存主体信号，GBA 保存三个低频 Worley 频段，主体与云缘侵蚀复用此图 |
| Weather.dds | 512 × 512 | RGBA 分别保存覆盖、云型、降水倾向和局部变化 |

选择其他种子、切换噪声模式或任一文件缺失、格式不符时，GPU 重新生成整套纹理，不改写文件。切回 Original 和种子 0 时重新读取默认资源。更新生成算法时应同步更新这套 DDS。测试中对比磁盘加载和 GPU 生成两条路径，固定机位的第 0、72、144、240、264 帧在 1280 × 720 取样区域的 RGB8 数据逐字节相同。

## 积云顶部

| 调整前 | 调整后 |
| --- | --- |
| [![调整前的尖顶](BeforeCrown.jpg)](BeforeCrown.jpg) | [![相同机位下的圆顶](CumulusLow.jpg)](CumulusLow.jpg) |

两图使用 Ocean 的 `cloudcam low`、Fair weather、种子 0 和暂停的风场。画面左侧近云的三角尖顶变成了几个相连的圆瓣。[俯视云顶](CumulusHigh.jpg) 使用 `cloudcam high`。

上升气流较强时，局部湿度对云顶高度的影响减小。积云上部用 4580 m 周期采样同一张体噪声，以 G、B 两个通道构造较大的圆瓣，原有 2120 m 周期的云瓣继续提供小尺度起伏。弱上升气流区域保留原来的高度曲线。云底、层积云和薄边的计算保持不变。

## 云体、薄边和阴影

| 近景调整前 | 近景调整后 |
| --- | --- |
| [![原来的云隙](NearEdgeBefore.png)](NearEdgeBefore.png) | [![增加近景卷边后的云隙](NearEdgeAfter.png)](NearEdgeAfter.png) |

两图取自 Ocean 场景的云合成结果。机位为 (0, 1250, 0)，看向 (1000, 1420, 120)，使用 Fair weather、Original、种子 0、160 步并暂停风场。按原像素裁取 2986 × 1692 画面中从 (885, 433) 开始的 830 × 475 区域。云隙上沿和左侧可见更多细小起伏，部分半透明边缘仍有采样颗粒。

[![低角度下的主体与薄边](TilingNuanceLow.jpg)](TilingNuanceLow.jpg)

低云在同一次视线行进中累积主体和薄边，共用光照。主视图根据射线进入低云层的距离分配步长。入口越近，越多采样集中在射线前段。入口距离达到 5 km 时，恢复原来的步长分布。最大步数仍由 **Cloud steps** 控制。

| 细节层次 | 噪声周期 | 距相机多远时淡出 | 单步多长时淡出 |
| --- | --- | --- | --- |
| 近处卷边 | 192 m | 2.5 至 6.5 km | 24 至 80 m |
| 薄边细纹 | 480 m | 3.5 至 10 km | 30 至 115 m |
| 主体起伏 | Cauliflower 为 970 m，其他为 1960 m | 9 至 24 km | 80 至 300 m |

距离和步长分别控制衰减，任一条件达到上限便跳过该档噪声采样。最近的太阳光采样和天空光探针只读取主体起伏。近处的低密度表面也将部分细纹计入主体，因此前后两团云重叠时，前景仍有轮廓。主体剩余透射率从 6% 升至 52% 时，逐渐切换到完整薄边的颜色、透射率和重投影距离。

**Natural** 减弱了阴影的蓝色和亮边的黄色，在明暗之间加入透过云体的散射光。阳光方向的远距离采样区间可能超过 2 km，固定取中点容易把一处浓云投成大块阴影。主视图沿光线在这些区间内分散采样，局部短距离采样保持稳定。单段光学厚度超过 1.25 后逐渐放缓增长，近处薄云的消光保持不变。太阳圆盘仍由天空着色器单独绘制。

| 调整前的阴影分界 | 调整后的同一机位 |
| --- | --- |
| [![俯视对照](TilingBalanceHigh.jpg)](TilingBalanceHigh.jpg) | [![俯视更新](TilingNuanceHigh.jpg)](TilingNuanceHigh.jpg) |

对照使用 Ocean 的 `cloudcam high`，Fair weather，种子 0，暂停风场。图片是色调映射前的场景颜色，显示器上的亮度与颜色会受输出设置影响。低角度图使用 `cloudcam low`。远处阴影的硬分界减弱了，原尺寸下仍可见少量细颗粒。

## 单张体噪声与平铺检查

默认 **3D noise → Original**。种子 0 使用 `509435d` 的 128³ RGBA 体噪声配方，积云核心直接读取 R，主体和云缘在三个周期复用同一张图。保留当前的天气图、局部云顶、额外云瓣、分层与光照。低云不使用噪声驱动的坐标扭曲。

| 双纹理 Billows | 单纹理 Billows | 早期单图 Original |
| --- | --- | --- |
| [![双纹理](TilingBeforeLow.jpg)](TilingBeforeLow.jpg) | [![单纹理](TilingSingleLow.jpg)](TilingSingleLow.jpg) | [![早期单图](TilingFinalLow.jpg)](TilingFinalLow.jpg) |

以下平铺对照保留调整云体明暗之前的结果。同一 Ocean 低机位、Fair weather、种子 0、暂停风场，太阳仰角 10.5°。前两张的积云主体配方相同，改动了细节来源、采样尺度与侵蚀权重。单纹理 Billows 的云缘柔和了，部分碎云也变少。第三张同时换用早期配方并调整层积云取样。由此无法单独归因于贴图数量。

| 层积云沿水平轴采样 | 倾斜采样并复用云瓣 |
| --- | --- |
| [![调整前](TilingBankA.jpg)](TilingBankA.jpg) | [![调整后](TilingBankC.jpg)](TilingBankC.jpg) |

两张均使用单纹理 Original，临时把相机固定在 11800 m 高度，垂直向下，垂直视场 45°，只开层积云。原先沿 X 和 Z 分别移动 4900 m、3980 m 时，主体会读回同一列噪声。改用正交旋转倾斜采样平面，再用已采样的云瓣调节密度。此处没有增加另一张纹理。

从 2986 × 1692 的 RenderDoc 场景颜色 PNG 计算灰度图，用标准差为 3 和 45 像素的高斯滤波结果相减，按重叠区域两侧的能量归一化，测量平移相关峰。X 方向 971–1069 像素范围从 0.490 降至 0.013，Z 方向 789–868 像素范围从 0.451 降至 0.042。另每隔 3 像素取样，在 500–1300 像素距离内检查所有方向，最高相关峰从 0.491 降至 0.130。数值只代表这个固定机位与种子。上图为便于查看的 JPEG 副本。

## 按参考图预览

Ocean 场景打开 **Volumetric clouds → Weather** 切换天气。用控制台命令切换视角，在 [Time of Day](../Atmosphere/README.md) 面板调时间和太阳轨道。下表为单纹理改动前的参考画面，使用 Billows、种子 0、Natural、太阳方位角 16°。云随风移动，重新进入场景或点击 **Reset clouds** 后再选天气可从初始风位移观察。输入 `resetcam` 回到海面。

| 预览 | Weather | 控制台 | 太阳仰角 |
| --- | --- | --- | --- |
| 海上散云 | Scattered cumulus | `cloudcam high` | 38° |
| 暖光碎云 | Scattered cumulus | `cloudcam high` | 10.5° |
| 连片云海 | Cloud sea | `cloudcam sea` | 38° |
| 浓积云 | Towering cumulus | `cloudcam tower` | 38° |
| 从地面看云底 | Fair weather | `cloudcam low` | 10.5° |

| 细碎积云 | 暖光下的云团 |
| --- | --- |
| [![海上散云](Scattered.jpg)](Scattered.jpg) | [![暖光碎云](Golden.jpg)](Golden.jpg) |
| **低层云海** | **浓积云** |
| [![云海](CloudSea.jpg)](CloudSea.jpg) | [![浓积云](Towers.jpg)](Towers.jpg) |

![低角度看积云](LowView.jpg)

Weather 一起修改低层高度范围、覆盖率、密度、边缘侵蚀与四个云量。它保留风、时间、光照、噪声模式和种子。**Valley mist** 将云底降至 300 m，厚度设为 780 m，适合在有高差的地形上观察。它使用球壳和场景深度，没有根据山谷地形模拟雾的流动。

| Ocean 默认视角 | Terrain 默认视角 |
| --- | --- |
| [![海洋](OceanView.jpg)](OceanView.jpg) | [![地形](TerrainView.jpg)](TerrainView.jpg) |

## 早期场景对照

![地形与体积云](Terrain.png)

![海面、云层与逆光](Ocean.png)

地形图保留了启用新噪声模式前的效果，相机曾临时向上抬约 8.7°。海洋图使用改动前的低云、Billows 和 Vivid sunset。截图来自 RenderDoc 的 HDR 场景颜色目标，未经过最终后处理，普通图片无法保留完整高光范围。

## 云型和分层

默认 **Low clouds** 只显示积云和层积云。要恢复之前的四云型混合，在 **Volumetric clouds → Cloud preset** 中选择 **Mixed**，或按需单独打开高积云、卷云。拖动任意云型滑条即可自由混合，滑到 0 关闭该云型。预设只改变四个云量，保留风、密度、总覆盖率和时间。**Reset clouds** 恢复全部默认值。

| 滑条 | 默认值 | 默认高度 | 形态 |
| --- | --- | --- | --- |
| Cumulus 积云 | 1.00 | 1.5–4.5 km | 较平的暗底、向上发展的亮顶和圆润的团块轮廓 |
| Stratocumulus 层积云 | 0.65 | 低层球壳的下部 | 横向相连的浅云团，团块之间有破口 |
| Altocumulus 高积云 | 0.00 | 5.2–5.72 km | 沿弯曲带状区域聚集的细小云块 |
| Cirrus 卷云 | 0.00 | 9.2–9.54 km | 透出蓝天的细长纤维，随高度发生风切变 |

![同一视角下的四种云型](CloudTypes.png)

上排从左到右为积云、层积云，下排为高积云、卷云。这张对照图取自早期分层版本，使用临时分屏测试，在同一帧为四个区域分别设置单一云量并仰视天空，关闭几何遮挡。正式版本通过预设切换。

造型参考地形旧天空盒 `Resource/Textures/HDRSky/SKY_HDR.dds`、[美国国家气象局云图](https://www.weather.gov/media/sgf/Education/cloud_chart.pdf)和[积云与卷云同框的实拍示例](https://www.tempo.com/noticias/ciencia/meteorologia-na-quarentena-aprenda-a-identificar-as-nuvens-do-ceu.html)。各层高度是场景参数，云型按外观近似。想要接近旧天空盒的破碎阴云，可从四个云量 0.2、1、0.65、0.1 开始调整。

## 彩云和噪声

体积云在引擎自己的 `CloudNoiseCS.hlsl` 中生成三维噪声，无需加载 UE 体纹理。**Cloud preset** 管理云型，**3D noise** 改变团块结构，**Cloud lighting** 调节光效。三者可以自由搭配。

| 3D noise | 形态 |
| --- | --- |
| Original（默认） | 使用提交 `509435d` 的三维噪声配方。积云核心以 12.8 km 为周期采样 R，仍然叠加当前的云瓣、局部云顶和云型剖面。 |
| Classic | 保留此前的 Perlin–Worley 配方，作为比较基准。 |
| Billows | 加入更大尺度的 Worley 团块，用三维梯度场改变大小团块的混合比例，形成起伏的云顶。 |
| Broken | 按不同轴向采样梯度噪声，加上脊状细节，形成更破碎的云带。 |
| Cauliflower（花菜型） | 用相交球簇和多尺度反相 Worley 塑造积云，较小的圆瓣聚集在大团块的侧面和顶部。 |

相同种子生成相同的天气图。Cauliflower 使用更大的局部天气采样周期，切换时云团位置和间距也会变化。模式会影响积云、层积云和高积云。卷云形状只依赖二维天气图，单独显示卷云时可换种子改变分布。

下表保留云缘修复前的预设对照，使用海洋场景默认视角、种子 0 和暂停的低云做对照，水面仍在运动。左上和右上可比较光效，其余三张彩云图可比较云形。点击图片可放大。

| Billows · No tint | Billows · Vivid sunset |
| --- | --- |
| [![关闭额外着色](NoTint.jpg)](NoTint.jpg) | [![默认彩云](Vivid.jpg)](Vivid.jpg) |
| **Classic · Vivid sunset** | **Broken · Vivid sunset** |
| [![经典噪声](Classic.jpg)](Classic.jpg) | [![破碎云带](Broken.jpg)](Broken.jpg) |

**Cloud lighting** 默认使用 **Natural**，保留暖色直射光和冷灰暗部。选择 **Vivid sunset** 可恢复增强的玫红霞光，**Pearlescent** 突出薄云虹彩，**No tint** 关闭额外霞光、虹彩和边缘增亮，仍保留大气和太阳的固有颜色。切换光效不会重烘焙噪声。

海洋场景可从默认太阳仰角 10.5° 开始，朝向太阳观察。降低太阳高度会加强金红色直射光和偏紫的暗部，升高太阳后霞光逐渐消退。虹彩集中在朝向太阳的半透明云缘，厚云和完全晴空不会出现彩带。参考 [WMO 虹彩云说明](https://cloudatlas.wmo.int/en/irisation-or-iridescence.html) 和 [NASA 虹彩云照片](https://science.nasa.gov/image-article/apod-2003-march-11-iridescent-clouds/)。这里以视线夹角、云体透射率和局部三维噪声估算 RGB 色带，未做光谱衍射求解。

| 控件 | 用途 |
| --- | --- |
| Noise seed / Apply seed | 输入无符号整数后应用。默认 0。相同模式和种子生成相同噪声，当前时间和风位移继续保留。 |
| New noise | 将当前种子加一并重新生成云形、Worley 细节和天气图。可在 Pause 下比较云形。 |
| Powder effect | 低云朝阳面的暗边和缝隙对比，范围 0 至 1。背向太阳观察云团时更容易辨认。 |
| Sunset color | 太阳低时的霞光强度。 |
| Iridescence | 薄云边缘虹彩强度。 |
| Rim glow | 逆光云边高光强度。 |

Powder effect 默认 1。Sunset color、Iridescence 和 Rim glow 范围为 0 至 2，默认值分别为 0.22、0.10 和 0.52，归零可关闭新增的彩云光效。参数对主视图和水面反射同时生效。

![海洋场景，种子 1](Seed1.png)

上图来自此前的 Classic 配方测试，在运行中从种子 0 切换到 1 后抓取。本页海面预览图为种子 0，两张图的相机角度不同。该测试通过临时程序切换参数，正式版本使用面板按钮。

## 早期云缘平铺和斜纹对照

同一海洋相机，Billows，种子 0，Vivid sunset，160 步。两次都暂停云层，等待历史收敛后，从 2986 × 1692 的 RenderDoc 场景颜色目标中截取左上角坐标为 (496, 0) 的 960 × 360 区域。建议按原图大小查看蓝天与亮边交界处。

| [修复前](EdgeBefore.png) | [修复后](EdgeAfter.png) |
| --- | --- |
| ![原有斜纹](EdgeBefore.png) | ![打散重复后的云缘](EdgeAfter.png) |

上面的早期对照使用了坐标扭曲。后续双纹理版本改用 714 m 和 183 m 的细节采样周期。当前低云复用单张 128³ 体噪声（采样周期见上方细节层次表），不使用噪声驱动的坐标扭曲。

另一个问题来自屏幕空间的规则采样相位。固定机位对照中，逐像素打散相位后，局部高频能量集中度从 38.9% 降至 16.0%。测量取两张全幅截图左上角 1440 × 384 的灰度图，减去标准差为 1 像素的高斯滤波结果，再按 48 × 48 分块加 Hann 窗。对半径超过 0.25 周期/像素的频率，每块取能量最高的 64 个频点，将其能量总和除以全部高频能量总和。此值反映规则纹理的集中程度，不能单独衡量云形质量。薄云边缘放大仍可见少量采样颗粒。

## 调节画面

| 控件 | 用途 |
| --- | --- |
| Coverage / Density | 分别调整云团占据范围与单位距离消光。观察逆光时先调覆盖率，再调密度。 |
| Base altitude / Thickness | 世界坐标以米为单位，Y 轴向上。默认云底 1500 m，厚度上限 3000 m。调整的是低层范围，天气场决定局部云顶。中层云底至少高出低层上界 650 m，高层云底至少高出中层云底 3000 m。 |
| Body detail | 主体起伏强度。范围 0 到 2，默认 1。降低可让大块受光面更平滑。 |
| Edge detail | 薄边细纹强度。范围 0 到 4，默认 1。设为 0 后仍保留主体起伏。超过 2 时逐步放宽边缘侵蚀限幅。 |
| Erosion / Rain | Erosion 设为 0 时上述两档额外细节都停用，Cauliflower 塑造圆瓣时的基础侵蚀仍保留。Rain 控制湿云的消光与变暗，不生成雨滴。 |
| Wind speed / Wind bearing | 云层风场独立于水面风场。风速改变时从已有位移继续积分。中层、高层平移速度分别为低层的 1.45 倍和 2.1 倍。 |
| Haze | 调整云体空气透视。 |
| Cloud steps | 主视图最大步数，默认 160，范围 64 至 256。仰视路径较短，实际使用步数随路径长度变化。 |
| Pause / Reset clouds | 单独暂停云层或恢复默认形态、位移和时间。暂停时仍允许相机移动和时域收敛。 |

## 接入与合成

Ocean 先生成反射和云影，再绘制海面并写深度，最后计算并合成可见云层。相机飞到云层上方后，海面反射依然从海平面向上采样。低于云底的海面和地形不会截断云层，此时仍使用逐帧抖动与历史重投影。海面网格以外的水色按平均辐亮度估算，仅用于海洋背景。

场景初始化时调用 `scene->EnableVolumetricClouds();`。传入 `false` 时，海洋与地形保留无云大气，其他场景恢复原场景天空。通用入口位于 `GraphicEffects/VolumetricClouds`，着色器位于 `Shaders/VolumetricClouds`。

- 开启动态天空的场景使用 TOD 主光。海洋与湖泊共享天空视图、空气透视与天体参数，按需请求反射与云影。夜间云量由 **Night coverage scale** 调节，设为 1 可保持昼夜覆盖率一致。
- `CloudNoiseCS` 仅在默认 DDS 缺失/格式不符、切换噪声模式或应用不同种子时写入一张 128³ 体噪声和一张 512² 天气图，合计 9 MiB。重载或生成时复用原资源并重置时域历史。主视图 t0 和 t1 为体噪声与天气图，t2 和 t3 为历史与场景深度。
- Original 的 R 通道已经混合 Perlin 和 Worley，Classic、Billows 和 Broken 使用 Worley 调整 Perlin FBM 的重映射下限，Cauliflower 用成簇的球体并集调整下限。GBA 保存三档反相 Worley。采样时用 0.625、0.25、0.125 加权三个频段，扩展云边并保留高密度核心。局部云量由天气图和手动覆盖率控制，先根据垂直剖面排除空样本，再按距离和步长复用同一张体噪声的不同周期进行侵蚀。主体纹理的 RG 也用于虹彩变化。
- 天气图 RGBA 分别存储覆盖、云型、降水倾向和局部变化。高积云也使用 Worley 细节，卷云由沿风向拉伸的多尺度二维天气噪声构成。
- 低云在 96 km 的大范围天气场上叠加局部天气场（Cauliflower 为 32 km，其他模式为 18.3 km），分别控制湿区、上升气流强度和局部云顶。积云用纵向拉长的核心与更小的三维圆形云瓣混合；层积云有单独的低矮剖面。低云的近表面采样还会向上探测局部遮挡，避免相同高度的云都得到一样的天空光。
- `CloudTraceCS` 根据逆视投影恢复射线，分别求与三个球壳相交的区间，按前后顺序合成并跳过层间空隙。默认 160 步预算下，中层和高层命中时分别分配 16 步与 5 步，余下预算用于低层，低层按距离增加步长。遇到空样本跳过光照，剩余透射率小于 0.004 时终止。低层每个有效样本最多向太阳锥形采样 6 次，反射用 4 次粗采样。中高层以局部厚度估算自遮挡。对每个有效散射点沿太阳方向投影，用上层天气场估算遮光，忽略单个小云块的精细投影。RGB 累积预乘辐亮度，A 保存剩余透射率。
- 主视图按当前渲染分辨率逐像素行进，开启超分辨率时以超分前的分辨率为准。空间使用独立的像素哈希作为初始相位，时间用黄金比例序列偏移。用可见性加权距离和风速估算云体位置，补偿风位移后投到上一帧。多层重叠处只保存一份历史，漏采时按相交的最近启用层低权重回投。透射率变化过大时拒绝历史，并限制高光历史范围。切换场景、调整参数或改变分辨率时重建历史。
- `CloudSkyPS` 直接读取同一像素的云辐亮度与透射率。单采样模式下，计算着色器先读场景深度，跳过位于云前的表面。穿入云层的几何按实际距离截断射线，再用预乘混合合成。MSAA 模式下仅在远平面深度通过的样本绘制天空。
- `CloudEnvironmentCS` 只为需要环境光照贴图的调用方执行。384² 上半球立体投影覆盖屏幕外反射，另有覆盖相机周围 16 km 的地面太阳透射率图。海面以 t7、t8 读取，分别用于反射和直射光遮挡。地形与其他材质尚未接入地面云影。

### 云体照明

参考原文第 2.2–2.6 节及第 3.3 节，向阳光方向积分时分开累积不含雨量增益的散射光学厚度 d 和包含雨量增益的消光光学厚度 τ。低云一阶散射在向阳面使用 `2 exp(-τ) (1 - exp(-2d))`，逆光时渐变回 `exp(-τ)`，保留银边。Powder effect 为 0 时仅关闭这个修正。引擎仍用双瓣 HG 相函数和两个额外散射阶次，视线透射率独立计算。

## 大气与色带

`CloudAtmosphere.hlsli` 从[大气模块](../Atmosphere/README.md)读取透射率、天空视图和空气透视。晴空多次散射由预计算表近似，云前空气按可见性加权距离查询。云内水滴相函数单独计算。可对照 [Hillaire 2020](https://doi.org/10.1111/cgf.14050)。

主颜色、后处理和升频输出在设备支持两种所需的 typed UAV 读取时使用 RGBA16F。引擎的旧路径保留 R11G11B10。泛光和 IBL 立方体保持原有紧凑格式。HDR 和 SDR 输出均在写入 10 位交换链前添加半个码值范围的空间抖动。颜色格式和显示抖动属于引擎共享路径，对其他场景也生效。

全分辨率历史每像素占用两组 RGBA16F，在 2986 × 1692 时合计约 77 MiB，每个已启用过的场景单独持有。相同分辨率下主视图射线数是每轴半分辨率的四倍。可调整 Cloud steps 控制成本。

## 技术依据与范围

- 用户提供的 [Real-Time Volumetric Clouds](https://app.notion.com/p/b9b67b4580464e6e9f5df1f7257b88ec) 与 [Volumetric Clouds Optimization](https://app.notion.com/p/42602a57715144a18a7d9bb747793eb9) 是建模和优化起点。低频主体、侵蚀与太阳锥采样参考 [Schneider 2015](https://www.guerrilla-games.com/read/the-real-time-volumetric-cloudscapes-of-horizon-zero-dawn)。
- 散射方向约定参照 [PBRT 相函数](https://pbr-book.org/4ed/Volume_Scattering/Phase_Functions)。多阶近似参照 [Wrenninge 等](https://history.siggraph.org/wp-content/uploads/2022/10/2015-Talks-Wrenninge_Art-Directable-Multiple-Volumetric-Scattering.pdf) 和 [Frostbite 的天空与云](https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/s2016-pbs-frostbite-sky-clouds-new.pdf)。高阶项采用经验权重，未做路径追踪标定。
- 对照 [Epic 体积云组件](https://dev.epicgames.com/documentation/unreal-engine/volumetric-cloud-component-in-unreal-engine) 和 [体积材质](https://dev.epicgames.com/documentation/unreal-engine/volumetric-cloud-material-in-unreal-engine?application_version=5.9) 的采样、阴影与多重散射控制。本地查看 UE 5.4.4 的 VolumetricCloud.usf、VolumetricRenderTarget.usf 和 2024 年的 ue5-main 快照。未获得 UE 5.9 完整源码。
- 参考 [Nubis³](https://www.guerrilla-games.com/read/nubis-cubed) 对密集体素细节和光采样开销的讨论，采用小体纹理复用、边缘细节分级和独立反射预算。未引入压缩距离场、流体模拟或动态分辨率。当前采用三个球壳，层间遮光、云前大气和运动补偿均为实时近似，主要面向室外光栅场景，不接管纯 DXR 管线。

## 验收

参考图预览章节的五张图取自 2986 × 1692 的 RenderDoc 场景颜色目标，使用临时启动参数设置机位和天气，未做最终色调映射。远处薄云在原始分辨率下仍能看到少量采样颗粒。五张机位对照采于修正高空水面反射之前，随后复测了 5800 m 俯视和地形默认视角。

5800 m 高空复测中，GPU 先生成反射与云影，再绘制海面，之后追踪并合成云。海面像素 (825, 890) 的 RGB 从 (0.026, 0.087, 0.156) 变为 (0.792, 0.739, 0.661)，云隙像素 (1360, 310) 的 RGB 保持 (0.038, 0.133, 0.225)。反射图透射率范围为 0 到 1。

在项目根目录执行 `cmake --build build --config Debug` 和 `cmake --build build --config Release`。检查五个 Cloud 着色器入口是否生成编译头。场景完整加载后再抓帧，检查云历史、合成深度、屏幕外反射和地面透射率。

增加彩云预设时使用 RTX 3080、D3D12、2986 × 1692 抓取默认海洋场景。主视图和反射使用同一组主体、天气与细节纹理，主视图云历史的 RGB 峰值约为 (5.06, 2.30, 2.31)，水面云影透射率约为 0.000084 至 1。通过临时测试参数暂停云层并比较三种噪声及两种着色，其中 Broken 在运行中从 Billows 切换。正式构建已移除测试参数并恢复风场运动。

分层云早期版本在 RTX 3080、D3D12、2986 × 1692 下检查了默认 Low clouds 预设。地形场景颜色目标为 RGBA16F。云合成前后，山体像素 (1500, 1360) 的 RGB 均为 (0.27954, 0.24683, 0.21082)，天空像素 (1500, 475) 从 (0.06070, 0.08014, 0.10303) 变为 (0.31885, 0.42090, 0.62500)。海洋场景的反射纹理透射率范围为 0 至 1，云影纹理透射率约为 0.000084 至 1。远云边缘在原始分辨率下仍有少量采样颗粒。

此前单层版本的颜色精度测试中，在合成后的晴空区域，x = 760、y = 42 至 73 的 32 个连续像素中，蓝色通道落在 0.52979 至 0.54443，保留 31 个值。在该范围内按 R11G11B10 的蓝色通道步距 1/64 对同一组数据重新量化，只能保留 2 个值。这项测试针对场景颜色精度，不代表显示器输出测量。未覆盖穿云飞行、快速转向或所有抗锯齿模式。
