# Motive MV — 极速音乐动效视频生成器开发计划

## 1. 目标与非目标

### 目标
- 开发一款 **无需 Adobe After Effects 模板**、一键生成 `Audio Spectrum 01 - Circular Spikes` 风格音乐动效视频的 Windows 原生桌面软件（同时提供 CLI 命令行模式便于批处理与自动测试）。
- **极致输出速度**：采用 **C++20 + Direct3D 11 / HLSL 全 GPU 渲染 + GPU 端 BGRA→NV12 打包 + 3 槽异步 Staging 纹理环形回读 + FFmpeg 硬件编码 (`h264_nvenc` 优先，自动回退 `h264_qsv` / `h264_amf` / `libx264`)**。
- **完整视觉组件还原**（对照参考截图与 AE 工程 `Audio Spectrum 01 (10 min) - Circular Spikes`）：
  1. 封面模糊背景（多遍高斯模糊 + 暗角 + 随节拍微动缩放与曝光呼吸 + 径向氛围光）。
  2. 居中环形尖刺音频频谱（Circular Spikes：缓慢旋转、双向尖刺、半透明斜纹/径向填充 + 高亮核心轮廓 + 多层辉光 + 径向射线）。
  3. 漂浮发光三角形粒子（空心描边 + 半透明发光填充 + 随音频脉冲）与微尘粒子。
  4. 底部光学光晕（Optical Flare）与 RGB 色差（Chromatic Aberration）。
  5. 底部 HUD：左下角正方形封面图、封面右侧发光作者名与歌名、右下角实时 `MM:SS` 计时、底部贯穿进度条与发光进度圆点。
  6. 歌词组件：支持内嵌歌词标签及同目录 `.lrc` 时间轴同步歌词与纯文本歌词，带发光与平滑淡入淡出过渡，位置可选（顶部居中 / 底部居中 / 隐藏）。
- **输入与元数据规则**：
  - 用户选择或拖拽音乐文件（MP3/FLAC/WAV/M4A/OGG/OPUS 等）。
  - **可编辑条目**：标题、作者、封面（支持自动从音频标签提取、更换、清除）、歌词（支持从音频标签或同目录 `.lrc` 自动读取、编辑、导入）。
  - **锁定条目**：音频长度（自动从音频精确读取，只读锁定不可手动修改）。

### 非目标
- 不依赖 After Effects 或任何外部 AE `.aep` 文件。
- 不依赖 Python/Electron/Chromium 等重型运行时，保持原生轻量单一 `.exe`（仅调用系统 DirectX/Win32 API 与 FFmpeg/FFprobe）。

## 2. 技术选型与自动化判断
- **语言与编译器**：C++20 + MinGW64 GCC 16.1 (`-O3 -march=native`)，通过 `build.bat` / `CMakeLists.txt` 一键构建。
- **渲染管线**：Direct3D 11 (`d3d11.dll`, `d3dcompiler_47.dll`) + Direct2D/DirectWrite (`d2d1.dll`, `dwrite.dll`) + WIC (`windowscodecs.dll`)。
- **编码管线**：原生 Win32 匿名管道（8MB 缓冲）直接将 GPU 打包好的 `NV12` 原始帧流送入 `ffmpeg -c:v h264_nvenc`，音频流原样封装或高质量 AAC 编码，一次完成合成。
- **自动化验证**：支持 CLI 模式并内置测试脚本生成带完整 ID3 标签（标题、作者、内嵌封面、LRC 歌词）的测试音频，实测端到端生成速度并抽帧视觉验收。

## 3. 目录结构与模块职责

```
d:\Project\Motive MV\
├── PLAN.md                 # 本开发计划与结构记录
├── README.md               # 使用说明、编译方法与架构文档
├── CMakeLists.txt          # CMake 构建配置
├── build.bat               # MinGW64 一键编译脚本
├── src/
│   ├── types.h             # 共享模型：TrackMetadata、RenderConfig、ColorTheme、LyricLine
│   ├── audio_metadata.h/cpp# 音频元数据读取（ffprobe 标签/锁定长度、ffmpeg 封面提取、同目录 .lrc 读取）
│   ├── audio_analyzer.h/cpp# FFmpeg 解码 PCM + 多线程 Radix-2 FFT + 对数频段映射 + 节拍平滑包络
│   ├── lyrics.h/cpp        # LRC 时间轴解析（支持双语同时间戳）与纯文本歌词插值
│   ├── shaders.h           # 全部 HLSL 着色器（背景模糊、环形尖刺、三角形/微尘粒子、径向光束、Bloom、色差、NV12 转换）
│   ├── gpu_renderer.h/cpp  # D3D11 + D2D/DirectWrite GPU 渲染引擎（实时预览 + 离屏异步导出）
│   ├── video_exporter.h/cpp# 异步渲染-回读-管道写入-FFmpeg 编码流水线与硬件编码器探测
│   ├── app_window.h/cpp    # 现代暗色原生 Win32 GUI（拖拽文件、实时 D3D11 预览、元数据编辑、锁定长度、进度显示）
│   └── main.cpp            # GUI 与 CLI 双模式入口
└── build/
    └── MotiveMV.exe        # 编译产物
```

## 4. 验收标准
1. MinGW64 `g++` 零错误编译生成 `build/MotiveMV.exe`。
2. 正确读取测试音频的标题、作者、封面、内嵌/LRC 歌词和精确音频长度；GUI 中音频长度严格锁定只读，其余 4 项均可自由编辑并实时反映在 D3D11 预览画面中。
3. 使用 NVIDIA RTX 3060 `h264_nvenc` 导出 1080p 60fps MP4，实测渲染+编码速度远超实时（目标 >= 2x 实时，即 >= 120 FPS）。
4. 导出视频通过 `ffprobe` 验证音视频流完整、时长准确，并抽帧人工视觉核对所有组件（模糊背景、环形尖刺频谱、漂浮发光三角形、光学辉光、左下封面、发光标题作者、底部进度条与圆点、右下时间、歌词）与参考截图高度一致。
