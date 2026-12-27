# 地形预设与调参

进入 **Terrain** 场景时，默认使用 **Legacy Noise**。在 GameDemo 左侧 **Scene → Active Scene** 选择 **Terrain**，展开 **Procedural Terrain → Landform → Preset** 即可切换到下方四个预设。切换后等下方状态显示 `render ready`，再判断效果。向后拉远并升高视点更容易看清谷底。

## 同机位对比

以下画面来自 DX12 实机抓帧。种子为 42，Height Scale 为 500，相机从 (1350, 880, -2300) 看向 (0, 70, 80)。

| 预设 | 轮廓与用途 | 同机位预览 |
| --- | --- | --- |
| Alpine Valley · 高山宽谷 | 连绵山脉向谷地逐渐降低，低处保留舒缓起伏。 | ![高山宽谷](AlpineValley.jpg) |
| Glacial Valley · 冰川宽谷 | 两侧山体更长，谷底更开阔，沿谷地保留轻微起伏。 | ![冰川宽谷](GlacialValley.jpg) |
| Rugged Ranges · 密集山脊 | 谷地较窄，山脊更密，坡面碎石起伏更强。 | ![密集山脊](RuggedRanges.jpg) |
| Rolling Foothills · 缓丘 | 降低山高，使用较柔和的基础噪声，关闭碎石层。 | ![缓丘](RollingFoothills.jpg) |

选择 **Legacy Noise** 可恢复原来的基础层、细节层、雪线和直接相加的生成方式。只想临时比较遮罩的作用时，取消勾选 **Shape mountains and valleys** 即可保留当前噪声层。

## 调出连绵山脉和起伏较小的山谷

1. 从 **Alpine Valley** 开始，先把 **Base Strength** 和 **Detail Strength** 调到 0，单独观察山体轮廓。
2. 用 **Range Scale** 控制山脉间距。增大 **Range Aspect** 拉长山脉，调整 **Range Angle** 改变走向，增加 **Range Warp** 让谷线更弯曲。**Mountain Height** 控制山体相对高度，增大 **Peak Exponent** 会压低山腰，让峰顶更突出。
3. 先试 **Valley Relief = 0.065**，希望谷地更舒缓时降到 0.04。该值控制谷地内几种尺度的缓坡，设为 0 只会关闭额外起伏，山脚仍沿弧线过渡。把 **Valley Width** 从 0.16 增到 0.25 会拓宽缓坡区域。**Valley Floor** 控制整片地形的基准高程，设为 0.05 且 Height Scale 为 500 时，基准高程为 25。
4. 先把 **Base Strength** 提到 0.7–1.0，观察延伸至山脚的次级山脊，再把 **Detail Strength** 提到 0.5–1.0，观察近处岩面。岩石细节在谷地衰减得更快。想改变细节尺寸时，展开 **Detail Layers** 调整 **Frequency**，频率越高，起伏越密。
5. 在 **Generation** 调整 **Height Scale** 会缩放整体高差。雪线在 **Materials → Snow Height** 中单独调整。

## 应用与重置

编辑参数后菜单显示 **Custom**。重新选择预设会替换形状参数、八个噪声层、初始高度比例和雪线。运行时编辑只在当前实例生效，重启不会自动保存。要改变启动预设，在创建地形前设置 `terrainInfo.Preset`，也可在运行中调用同一套切换逻辑。

```cpp
terrainInfo.Preset = TerrainLandformPreset::GlacialValley;
// After construction, switch the existing terrain on the update thread.
mProceduralTerrain->ApplyLandformPreset(TerrainLandformPreset::RuggedRanges);
```

山谷来自扭曲的低频噪声场，坡面叠加原有噪声层。该方法可控制整体形状，不模拟真实河流冲刷或冰川侵蚀。
