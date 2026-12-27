# VGE — Modern Vulkan 1.3 C++23 Module Game Engine

基于 **Vulkan-Hpp C++23 命名模块（`import vulkan;`）+ `vk::raii` + Vulkan 1.3 Dynamic Rendering & Synchronization2 + GLFW + GLSL** 构建的现代模块化游戏引擎框架，完整集成 **VMA 显存分配器、glTF 2.0/纹理资源系统、声明式 Render Graph + 多 Pass PBR/Shadow/后处理、EnTT ECS 与 Dear ImGui 编辑器界面**。

## 核心子系统

1. **VMA 显存分配器（`vge:allocator`）**
   - 集成官方 GPUOpen **Vulkan Memory Allocator (`v3.2.1`)**，统一管理 `Buffer` 与 `Image` 的设备本地分配、Staging 上传、持久映射与实时显存统计（`Allocator::stats()`）。
2. **模型与资源加载（`vge:asset`）**
   - 集成 **cgltf (`v1.14`)**（支持 `.gltf` / `.glb`、内嵌 base64 缓冲、PBR Metallic-Roughness 材质与自动切线/法线计算）与 **stb_image**（PNG/JPG/TGA/HDR 纹理加载）。
   - 内置 `AssetManager`、1×1 兜底纹理、`PBRMaterial` GPU 实时同步、以及程序化几何体（Cube / Sphere / Plane）与法线贴图生成器。
3. **声明式 Render Graph + 多 Pass PBR 渲染管线（`vge:render_graph`、`vge:pbr`）**
   - `RenderGraph` 自动追踪资源读写状态，按 Pass 批量生成精确的 **Vulkan 1.3 Synchronization2 (`vk::ImageMemoryBarrier2`)** 布局转换与内存屏障。
   - 内置四阶段现代 PBR 渲染管线：
     1. **Directional Shadow Map Pass**（2048×2048 `D32_SFLOAT` + Slope Depth Bias）
     2. **HDR Cook-Torrance GGX PBR Pass**（法线贴图、3×3 PCF 软阴影、方向光 + 最多 8 盏动态点光源、半球环境光，输出 `RGBA16F`）
     3. **ACES Filmic Tone Mapping Post-Pass**（无顶点全屏三角形、可调曝光与暗角）
     4. **ImGui Editor Overlay Pass**（`LoadOp::eLoad` 叠加渲染）
4. **EnTT ECS 与 Dear ImGui 编辑器 UI（`vge:ecs`、`vge:imgui`）**
   - 集成官方 **EnTT (`v3.14.0`)** 驱动 `Scene` 实体与组件（`TagComponent`、`TransformComponent` 父子层级、`MeshRendererComponent`、`AnimatorComponent`、`WowGeosetComponent`、`LightComponent`、`SpinComponent`）。
   - 集成官方 **Dear ImGui (`v1.91.8`)** Vulkan 1.3 Dynamic Rendering 后端，提供纯 C++23 模块化 `vge::ui::*` 控件封装。
5. **魔兽世界人物与场景完整管线（`vge:wow_blp`、`vge:wow_m2`、`vge:wow_world`、`vge:skeleton`）**
   - **原生 `.m2` + `.skin` + `.blp` 支持**：兼容经典/WLK `MD20` 与正式服 `MD21`（含 `SFID` / `TXID` 分块），自动 Z-up → Y-up 坐标转换、int16 压缩四元数解码、纯 C++ BLP2 解码（调色板 / Raw BGRA / DXT1 / DXT3 / DXT5）。
   - **增强 glTF 2.0 / GLB 骨骼动画导入**：完整支持 `wow.export` 导出的双节点骨骼（`bone_*_p -> bone_*`）与 Alpha Cutout、双面渲染。
   - **暴风城场景与地形管线**：支持 `.obj` + `.mtl` + `*_ModelPlacementInformation.csv` 自动拼装、原生 `.wmo` / `.adt` 地形、叠加加载（Append World）与一键可走地面。
6. **2D/3D 音频系统（`vge:audio`）**
   - 集成单头文件 **miniaudio (`v0.11.22`)**（macOS 原生 CoreAudio），支持 2D 循环 BGM、3D 空间衰减音效（听者实时绑定相机与人物）、主音量/静音控制与无音频设备安全降级。
   - 内置 6 个程序化生成的 WAV 音效资源（`sandbox/assets/audio/`：脚步、跳跃、落地、攻击、区域发现钟声、暴风城主题循环 BGM）。
7. **完整物理引擎（`vge:jolt`）**
   - 集成官方 **Jolt Physics (`v5.3.0`)**，提供静态世界 `MeshShape` BVH 碰撞体、动态刚体（可堆叠/弹跳/被人物推开的木箱与金属球，自动同步至 ECS）、`CharacterVirtual` 胶囊角色控制器（自动上台阶、坡度限制、推刚体）、Sensor 触发器区域（区域发现）与 3D BVH 射线检测。
8. **场景序列化与 3D 视口 Gizmo 编辑器（`vge:scene_io`、`vge:gizmo`）**
   - 基于 `nlohmann/json` 的 `.vgescene` 场景保存/加载（世界、角色、位置朝向、动态/静态道具、触发区域、光照/雾效/曝光参数）。
   - 支持 3D 视口左键点击射线拾取（Ray-vs-AABB）与 RGB 三轴 **Translate / Rotate / Scale 3D Transform Gizmo**，拖拽实时同步物理刚体。
9. **游戏内 WoW HUD、相机防穿墙与多线程异步加载（`vge:jobs`）**
   - **相机防穿墙**：基于 Jolt BVH 射线检测，建筑/墙体遮挡时平滑拉近第三人称相机。
   - **多线程 `JobSystem`**：后台线程池异步解析大型模型/世界文件，解析完成后通过主线程 GPU 上传队列（`pumpMainThread()`）安全创建 Vulkan 资源，界面不卡顿。
10. **动作打击战斗系统与 GPU HDR 特效（`vge:combat`、`vge:vfx`）**
    - **《黑神话：悟空》级武侠动作战斗**：5 段轻击连招（`J`）、三种棍势切换（`Z`：`劈棍 Smash` / `立棍 Pillar` / `戳棍 Thrust`）、3 颗聚气豆（Focus Orbs）蓄力重击（`K`）、**完美闪身（`L` 子弹时间慢动作 +55 棍势）**、**识破反击（轻击中按 `K`）**、**完美弹反/格挡（`C`）**、锁定（`Tab` / 中键）与 4 大法术（`[1]` 定身法、`[2]` 铜头铁臂、`[3]` 聚形散气、`[4]` 玉液葫芦），以及 **土地庙（`[H]`）** 休整回满。
    - **二阶段 Boss AI（`黑风大王`）**：半血自动转入二阶段（红光冲击波 + 强化伤害 + 360° 范围横扫），支持攻击令牌排队、红光 `!` 前摇预警、金色定身冻结、受击硬直与破防处决。
    - **GPU HDR 刀光与火花粒子管线**：新增 `vfx.vert` / `vfx.frag` 加色混合（Additive）HDR 渲染管线，支持绑定真实武器骨骼挂点的刀光拖尾（Ribbon Trail）、火花、弹反金环、定身符文、聚形迷雾、葫芦疗愈光点与庙宇香火余烬。
11. **Unreal 级次时代渲染管线与 14 个 SPIR-V 着色器（`vge:pbr`）**
    - **3 级级联阴影图集（`4096×2048` CSM Atlas）** + **16-tap 旋转泊松盘软阴影** + 几何高光抗锯齿。
    - **物理 Rayleigh/Mie 大气天空穹顶 + 动态 FBM 飘云**（`sky.vert`/`sky.frag`）与 **指数高度雾 + 金色 Mie 丁达尔散射**。
    - **Clearcoat 双层漆面清漆 + Subsurface 次表面散射 + 轮廓边缘光**（匹配朱漆寺庙立柱、黑瓦檐角、皮肤与松针）。
    - **半分辨率 SSAO + 深度感知双边滤波模糊**（`ssao.frag`/`ssao_blur.frag`）。
    - **5 级 Dual-Kawase HDR Bloom**（Karis 抗闪烁降采样 + 帐篷滤波加色升采样）。
    - **电影级后处理合成 + FXAA 3.11**：支持 **体积丁达尔光束（God-Rays）**、**ACES / AgX Cinema / Reinhard** 三种色调映射、色温/对比度/饱和度调色、胶片颗粒、动态色散脉冲与线性空间 FXAA。
12. **骨骼挂点武器系统与「黑风山 · 观音禅院」程序化世界（`vge:wuxia_world`、`BoneAttachmentComponent`）**
    - 完整计算并缓存 `globalBoneMatrices`，支持将 **如意金箍棒**、**轩辕神剑**、**黑风偃月刀**、**玄铁长枪** 或任意外部 `.glb`/`.obj` 武器实时挂载到角色任意手部骨骼，并可在 UI 中拖拽微调握持偏移、旋转与缩放。
    - 内置 **黑风山 · 观音禅院** 3D 场景（44m 石板院落 + **雨后积水反光 PBR 粗糙度与清漆水洼**、阶梯大殿、朱漆清漆立柱、飞檐黑瓦、动态呼吸火光青铜香炉、土地庙、群山环抱与古松），配备 4 套氛围预设（黄昏 / 破晓 / 血月 / 青岚）与 3 档画质预设（Cinematic Epic / High / Performance），支持独立图形配置 JSON 保存与加载。
13. **VGE 2.1 画质、动作与次时代角色全面升级（`vge:wuxia_character`）**
    - **纹素对齐级联阴影与 Split-Sum IBL 光影**：CSM 阴影图集改为光源原点对齐 + **Texel Snapping** 与法线偏移世界空间 Bias，消除阴影闪烁与爬行；`pbr.frag` 集成 Unreal **Karis `envBRDFApprox()` Split-Sum IBL**、动态云影反射与暖色庭院反弹 GI。
    - **`RG16F` GTAO + 屏幕空间接触阴影 + 电影级色调映射**：半分辨率 AO 通道升级为 `RG16F`（`R = 16-tap 旋转半球 GTAO`、`G = 8-step 太阳方向接触阴影`），并由深度感知双边模糊同时滤波；`tonemap.frag` 升级为 **Stephen Hill ACES RRT+ODT** 与增强版 **AgX Cinema**，搭配 0.18 中灰枢轴对比度与亮度感知 AO。
    - **26 骨 AAA 雕塑级武侠角色与 18 套武术动作**：内置 **天命人（Destined One）**（紧箍咒、凤翅紫金冠、双 1.4m 雉鸡翎、明代山文甲 PBR 贴图与绯红披风）、**黑风大王** 与 **黑风妖将** 三套平滑放样建模角色，完整配备 `Stand` / `Walk` / `Run` / `Jump` / `Attack_Light1..5` / `Attack_Heavy_Smash` / `Attack_Heavy_Pillar` / `Attack_Heavy_Thrust` / `Dodge_Roll` / `Block_Guard` / `Spell_Cast` / `Hit_Flinch` / `Stagger_Kneel` / `Death_Fall` 共 18 套多关键帧动作。
    - **Hermite 平滑插值与程序化布料/翎毛物理**：`Skeleton` 采样引入 Hermite 缓动与线性混合，兼顾打击爆发力与动作流畅度；`Scene::update()` 实时驱动 `CapeUpper/Mid/Lower` 与 `PlumeL/R` 弹簧摆动与转弯侧倾。
14. **VGE 2.2 真 HDR 立方体天空盒子与多层全局光照 GI（`vge:environment`）**
    - **Vulkan HDR Cubemap 天空盒（`RGBA16F` 6 面 + 多级 Mip）**：内置 4 套 360° 山峦全景程序化天空盒（**晚霞群峰 / 云海破晓 / 血月星空 / 水墨青岚**，含三层无缝山脉剪影、星河、血月月海与云海），并支持拖入/加载任意等距柱状 `.hdr` / `.png` / `.jpg` HDRI 全景贴图（`stbi_loadf`）。
    - **L2 球谐函数（SH9）漫反射 GI + 5 级 GGX 预滤波镜面环境贴图**：实时将天空盒投影为 9 阶球谐辐照度系数（通过能量守恒校验）并生成 5 级 GGX 重要性采样预滤波 Cubemap，配合天空遮蔽（Sky Visibility）与多级暖色庭院反弹 GI。
    - **实时半分辨率屏幕空间全局光照（SSGI）**：新增 `ssgi.frag`（8 方向余弦加权半球 6 步光线步进）与 `ssgi_blur.frag`（5×5 深度感知双边降噪），计算朱漆立柱、日光石板、青铜香炉与 HDR 刀光火花的动态彩色间接反弹光，并支持 **动态昼夜循环（Time of Day）**。
15. **VGE 2.3 无缝开放大世界、坐骑飞行、水下游泳与无缝室内建筑（`vge:traversal`、`vge:open_world`）**
    - **无缝大地图流式加载（`OpenWorldStreamer`）**：基于确定性多生物群系高度场与 `64m × 64m` 区块流式加载（`7×7` 加载环、LOD0/LOD1 无缝网格与网格缓存），配合 Jolt 增量静态碰撞体（`addStaticMesh` / `removeStaticMesh`），全程零加载画面。
    - **陆地坐骑 & 飞行坐骑**：按 `[M]` 召唤 **墨麒麟战马（War Steed）**（高速疾驰、四蹄奔跑动画、转向侧倾与 `1.15m` 高跨障）；按 `[V]` 召唤 **苍穹应龙（Sky Dragon）**（完整 3D 飞行、`Space` 上升 / `Ctrl` 或 `X` 下降 / `Shift` 冲刺加速、双翼扇动与 Jolt 3D 碰撞）。
    - **水下游泳模式与水体渲染（`water.frag`）**：新增 **碧波灵湖（Jade Mirror Lake）** 与地下暗池，配备菲涅尔天空盒反射、波浪法线扰动与水下斯涅尔窗；入水自动切换游泳、浮力与 3D 潜水、**氧气呼吸条**、水下焦散光斑、气泡特效与全屏水下折射深度雾。
    - **无缝可进入建筑（城堡 / 地洞 / 地下城）**：真正可步行的开放式建筑与地形洞口镂空——**黑曜王城（Obsidian Citadel，含主城门、王座大殿与二层回廊楼梯）**、**幽冥溶洞（Whispering Cavern，下行隧道、发光水晶洞穴与地下暗池）**、**玄阴地宫（Abyssal Crypt Dungeon，24 级石阶、火把长廊与古妖宝库）**，配合 **16 盏最近动态点光源** 排序上传与室外/室内平滑光照过渡（共 **17 个 SPIR-V 着色器**）。

## 目录结构

```text
.
├── CMakeLists.txt
├── CMakePresets.json
├── third_party/              # VMA, Dear ImGui, EnTT, stb_image, cgltf
├── engine/
│   ├── CMakeLists.txt
│   └── src/
│       ├── vge.cppm          # 主模块导出
│       ├── math.cppm         # 向量/矩阵/Vulkan 透视与正交投影/AABB
│       ├── window.cppm       # GLFW 窗口与输入封装
│       ├── context.cppm      # Vulkan Instance / PhysicalDevice / Device / Queue
│       ├── allocator.cppm    # VMA 显存分配器与统计
│       ├── buffer.cppm       # VMA GPU Buffer (Vertex/Index/Uniform/Storage/Staging)
│       ├── image.cppm        # VMA Image / Texture / Depth / Sampler / Sync2 转换
│       ├── swapchain.cppm    # 交换链与深度缓冲
│       ├── descriptor.cppm   # DescriptorSetLayoutBuilder / Allocator / Writer
│       ├── pipeline.cppm     # ShaderModule / Graphics & Compute Pipeline Builder
│       ├── renderer.cppm     # Frames-in-Flight 渲染循环与同步管理
│       ├── render_graph.cppm # 声明式 Render Graph + 自动 Sync2 屏障
│       ├── asset.cppm        # glTF 2.0 (cgltf) + stb_image + Mesh/Material 管理
│       ├── ecs.cppm          # EnTT ECS 场景与组件接口
│       ├── ecs_impl.cpp      # EnTT 底层实现单元
│       ├── imgui_layer.cppm  # Dear ImGui Vulkan 1.3 Dynamic Rendering 后端
│       ├── pbr_renderer.cppm # 多 Pass PBR / Shadow / ACES 后处理管线
│       └── app.cppm          # Application 生命周期基类
└── sandbox/
    ├── CMakeLists.txt
    ├── assets/
    │   └── crystal.gltf      # 内嵌二进制缓冲的标准 glTF 2.0 黄金水晶模型
    ├── shaders/
    │   ├── shadow.vert       # 阴影贴图 Pass 顶点着色器
    │   ├── pbr.vert          # PBR 顶点着色器（TBN + Shadow Coord）
    │   ├── pbr.frag          # Cook-Torrance GGX PBR + PCF 软阴影 + 多光源
    │   ├── tonemap.vert      # 全屏三角形后处理顶点着色器
    │   └── tonemap.frag      # ACES Filmic 色调映射 + 曝光 + 暗角
    └── src/
        └── main.cpp          # 交互式 3D PBR 场景编辑器示例
```

## 编译与运行

```bash
# 配置与编译（Debug）
cmake --preset default
cmake --build --preset default

# 运行单元测试（BLP2、骨骼、Jolt 物理、音频、JSON 场景、JobSystem、3D 射线拾取）
./build/debug/sandbox/vge_wow_test

# 运行 3D PBR 场景与 WoW 游戏沙盒
./build/debug/sandbox/vge_sandbox
```

## 示例交互说明

- **角色移动与视角**：`WASD` 移动、`Shift` 切换走/跑、`Space` 跳跃（带 Jolt 物理上台阶与推箱子）、鼠标右键拖拽旋转第三人称视角（自动 BVH 防穿墙）、滚轮缩放、`G` 将人物安全空投到相机下方、`R` 重置视角、`ESC` 退出
- **HUD 与快捷技能栏**：`F1` 切换纯净游戏模式 / 编辑器面板；按键 `1–6` 或点击底部技能栏触发攻击（带物理冲击波）、生成动态木箱、生成弹性金属球、切换物理引擎、快速保存场景、快速读取场景
- **3D 视口拾取与 Gizmo**：在 3D 视口左键点击人物或道具即可选中并显示 RGB 三轴 **Translate / Rotate / Scale 3D Gizmo**，直接拖拽编辑位置/旋转/缩放并同步 Jolt 物理
- **拖放加载**：直接从 Finder 拖入 `.m2` / `.gltf` / `.glb`（人物）、`.obj` / `.wmo` / `.adt`（暴风城/地形场景，走后台异步线程池加载）或 `.blp` / `.png`（替换皮肤）
- **场景保存与监控面板**：支持一键保存/读取 `.vgescene` JSON 场景文件；实时查看 FPS 曲线、**VMA** 显存占用、**Render Graph** Sync2 屏障统计、音频混音控制与物理刚体数
