# Motive MV Studio — 极速音乐动效视频生成器

不依赖 Adobe After Effects 模板，基于 **C++20 + Direct3D 11 / HLSL + Direct2D/DirectWrite + GPU 硬件编码 (NVIDIA H.264 / HEVC NVENC · Intel QSV · AMD AMF)** 一键生成高还原度音乐动效视频，默认支持 **MKV 无损原音封装（直通 FLAC / WAV / OPUS / MP3，零重编码损耗）** 与 MP4 通用封装。

## 核心特性

1. **极速 GPU 渲染、自定义高帧率/高码率输出与无损 MKV 封装**：
   - 100% 原生 C++20 编译（`-O3 -march=native`），GPU 端直出 BT.709 NV12 + 3 槽异步回读 + 独立管道写线程直连 FFmpeg `h264_nvenc` / `hevc_nvenc`，支持 **自定义帧率（1–240 FPS）与自定义视频码率（1–500 Mbps，支持小数如 `12.5`）**（最高 4K 极速导出）。
   - **默认输出至软件目录 `outputs` 文件夹**：自动检测并创建程序同目录下的 `outputs` 文件夹作为默认输出路径，避免污染原音乐目录。
   - **MKV 容器（默认）**：采用 `-c:a copy` 无损直通音频流，完整保留 16/24-bit FLAC、WAV、OPUS 等无损高解析音轨；**MP4 容器**：自动识别直通 MP3/AAC 或高质量 AAC 320k 并加 `-movflags +faststart`。
   - **轻量现代深色 Studio 界面 & 音画同步预览**：零外部运行时依赖（单文件 `< 4 MB`），原生 GDI+ 抗锯齿深色圆角卡片、自绘发光滑块/胶囊开关/暗色下拉框与拾色预览；内建 `winmm` 低延迟预览音频播放，支持拖动实时寻址、静音切换与独立预览音量调节。
   - **按模板独立自动保存**：所有基础输出设置（格式、分辨率、帧率、编码器、码率、预览音量）全局自动保存，4 套模板各自的高级特效、配色、歌词位置、字体字号与开关参数均**按模板分别保存**至 `settings.ini`（`[template_0..3]`），来回切换模板或重启软件均不会重置已调参数；点击「恢复模板默认」仅重置当前模板。
2. **4 套动效预设模板**：
   - **AE 环形尖刺（Circular Spikes）**：完整对照 AE `.aep` 工程与成品逐层还原：
     - 4096 点线性频率 FFT（`20–1100 Hz` / 100 频段，1 频段对应 1 精确 FFT Bin，不压碎中高频谐波尖刺）。
     - 精确 6 套 AE `Controls` 配色表（`Ice / Water / Fire / Gold / Magic / Silver` + 自动封面取色 + 自定义取色器）。
     - `5. Background` 60% 不透明度融合 `BG Ramp`、`Particle Polygons`（9 秒寿命 + `Find Edges 20%` + `AudSpect 97%` 径向遮罩）与 `Particle Dust`。
     - 三级 HDR 辉光管线（`Visual [6]/[9]` 12px 贴身饱和辉光副本 + `Visual [4]` 50px 中距辉光 + 1/4 分辨率 200px 大气宽域泛光）、节拍触发 `CC Radial Blur`、**全模板通用**的底部 `Optical Flares` 光学光晕、`Visual RGB` 径向色差、零马赛克多尺度平滑 `Titles - Glow` 光学文字辉光、`Controls [8]` 2% 防色带噪点以及像素级对齐的底部封面/标题/进度条 HUD。
   - **沉浸封面 + 右侧滚动歌词 + 底部纯圆柱**：左侧高清封面自然羽化融入封面主色深色氛围背景，右侧显示歌曲标题/专辑/歌手与**支持自动换行**的多行平滑滚动双语歌词（顶部/底部羽化渐隐），底部为独立圆头纯圆柱频谱（无柱顶连线），同样支持底部光学光晕。
   - **圆盘封面 + 环绕纯圆柱 + 右侧滚动歌词**：左侧旋转圆形封面搭配紧贴外环的独立纯圆柱胶囊频谱（无柱顶连线），右侧支持自动换行的多行平滑滚动歌词，支持底部光学光晕。
   - **AE 横向镜像尖刺（Linear Spikes）**：居中横向镜像锐利尖刺波形 + 3D 翻滚三角形粒子。
3. **参数预设存取 + 三标签页智能过滤控制（仅显示当前模板生效项）**：
   - **顶部常驻「参数预设」栏**：支持将当前模板、特效、字体与布局参数保存为自定义命名预设（存储在 `presets\*.ini`），一键下拉切换或删除，CLI 同步支持 `--load-preset` 与 `--save-preset`。
   - **按当前模板自动过滤参数**：切换模板时，界面会自动隐藏当前模板不会调用的无效项（如水平模板隐藏圆环半径/起始角度/旋转速度，AE 模板隐藏专辑栏，纯圆柱模板隐藏尖刺中轴圆环等）并自动紧凑重排。
   - **Tab 1（媒体与歌词）**：音乐文件（支持 FLAC/WAV/MP3/M4A/OPUS）、**音频长度（自动读取·锁定不可编辑）**、可编辑的 **标题、作者、专辑（分屏/圆盘模板）、封面图（独立）、背景图（独立，支持一键「同封面」或清空切 AE 暗背景）、歌词（自动读标签或同目录 `.lrc`，全模板支持超长自动换行）**。
   - **Tab 2（AE 特效参数·实时预览）**：16 项实时滑块——频谱条数（32–160）、高度灵敏度、起始/截止频率、平滑度、圆环半径/起始角度/旋转速度（环形模板）、3D 粒子密度、Bloom 辉光、RGB 色差、**底部光学光晕（全模板可用，150% 下主光源控曝、环境广域增亮）**、背景模糊度、背景暗化、节拍呼吸缩放、**节拍呼吸联动加深背景模糊开关与加深幅度（0–200%）**，以及一键重算 FFT 与恢复默认。
   - **Tab 3（字体与布局·实时预览）**：**标题/作者字体与字重、歌词字体与字重独立配置**（系统已安装字体下拉选择 `EnumFontFamiliesExW` + 细体 300 / 常规 400 / 中粗 600 / 粗体 700）、文字颜色模式（跟随 AE 预设 / 纯白 / 自定义取色器）、**进度圆点外环颜色（全模板支持跟随主题 / 纯白 / 自定义取色器）**、9 项尺寸与辉光滑块（**标题字号、歌手字号、歌词字号、时间字号、封面大小 %、进度条粗细、多尺度零马赛克光学文字发光强度、圆点发光外环强度、流星拖尾曳光强度**）、**模板 1 & 4 歌词转场开关与转场风格（关闭即硬切换，开启当前提供「淡入淡出」并预留多风格扩展）**，以及 7 项按模板过滤的组件开关。

## 编译与使用

- 一键编译：`build.bat` → 生成独立可执行程序 `build\Motive MV Studio.exe`。
- 桌面端模式：直接双击运行 `build\Motive MV Studio.exe`，支持拖拽音频、封面/背景图、`.lrc` 歌词文件；默认输出到软件同目录 `outputs\` 文件夹（不存在时自动创建）。
- 命令行模式（示例）：
  ```bat
  :: AE 环形尖刺 + 120 FPS + 22.5 Mbps + H.265 HEVC NVENC + MKV 无损 FLAC 直通
  "build\Motive MV Studio.exe" --input "song.flac" --template spikes --encoder hevc --fps 120 --bitrate 22.5

  :: 自定义字体、字号、封面尺寸与主题色
  "build\Motive MV Studio.exe" --input "song.flac" --output "custom.mkv" --template spikes --color "#FF6B8B" --font "Microsoft YaHei UI" --font-weight 700 --title-size 56 --artist-size 32 --cover-size 65 --bar-thickness 3.8 --titles-glow 1.4

  :: 沉浸封面 + 右侧滚动歌词 + 底部纯圆柱 (自动取色 + 自定义字体与文字颜色)
  "build\Motive MV Studio.exe" --input "song.flac" --output "song_lyrics.mkv" --template cover-bars --preset auto --font "Segoe UI" --font-weight 600 --title-size 58 --lyric-size 38 --text-color "#E6F4FF" --fps 60

  :: 圆盘封面 + 环绕纯圆柱 + 右侧滚动歌词
  "build\Motive MV Studio.exe" --input "song.flac" --output "song_disc.mkv" --template disc-bars --preset auto --fps 60
  :: 保存并复用自定义参数预设
  "build\Motive MV Studio.exe" --input "song.flac" --output "out.mkv" --load-preset "我的预设"
  ```
  完整参数列表可运行 `"build\Motive MV Studio.exe" --help` 查看。
