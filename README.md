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
5. **魔兽世界人物模型完整管线（`vge:wow_blp`、`vge:wow_m2`、`vge:skeleton`）**
   - **原生 `.m2` + `.skin` + `.blp` 支持**：兼容经典/WLK `MD20` 与正式服 `MD21`（含 `SFID` / `TXID` 分块），自动 Z-up → Y-up 坐标转换、int16 压缩四元数解码、纯 C++ BLP2 解码（调色板 / Raw BGRA / DXT1 / DXT3 / DXT5）。
   - **增强 glTF 2.0 / GLB 骨骼动画导入**：完整支持 `wow.export` / WoW Model Viewer 导出的带蒙皮与动画 `.gltf` / `.glb`。
   - **GPU 骨骼蒙皮与动作混合**：主 PBR 与 Shadow Map Pass 共享 `BonePalette` SSBO（阴影同步蒙皮），支持 Stand / Walk / Run / Attack 等序列切换与 Cross-Fade 平滑混合。
   - **Geoset 部位定制与拖放换肤**：支持按魔兽官方 Geoset 分组实时开关发型、护手、靴子、护肩、披风等部位；支持直接从 macOS Finder 拖入 `.m2` / `.gltf` / `.glb` 加载人物，拖入 `.blp` / `.png` 实时替换皮肤纹理。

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

# 运行 3D 场景编辑器示例
./build/debug/sandbox/vge_sandbox
```

## 示例交互说明

- **相机控制**：按住鼠标右键拖拽旋转视角，或使用 `WASD` / 方向键缩放与旋转，`Q / E` 调整俯仰，`R` 重置相机，`ESC` 退出
- **Scene Hierarchy 面板**：浏览/选中 EnTT 实体，实时新建 Sphere / Cube / Point Light 或删除实体
- **Inspector 面板**：实时编辑选中实体的 Transform、PBR 材质（Base Color / Metallic / Roughness / Normal Scale / Emissive）、点光源参数与旋转动画
- **Render & VMA Monitor 面板**：实时查看 FPS 曲线、**VMA** 活跃分配数与显存占用、**Render Graph** 各 Pass 读写统计与 Sync2 屏障数，以及阴影/ACES 色调映射/曝光/太阳角度/线框模式开关
