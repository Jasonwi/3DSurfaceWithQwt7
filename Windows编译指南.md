# 在 Windows 上编译三维曲面查看器

本文使用 **Windows x64、Visual Studio 2022、Qt 6.8.x MSVC 2022 64-bit 和 CMake**，编译目标为 `qwtplot3d`。程序启动时显示高斯曲面，也可以导入带 X、Y 坐标的厚度矩阵 CSV。

## 1. 安装工具

- 在 Visual Studio Installer 中安装 Visual Studio 2022 或 Build Tools 2022。选择「使用 C++ 的桌面开发」，勾选 MSVC v143 x64/x86 工具、Windows SDK 和用于 Windows 的 C++ CMake 工具。
- 使用 Qt 安装器安装 Qt 6.8.x 的 **MSVC 2022 64-bit** 桌面组件，包含 Qt Widgets、OpenGL Widgets 和 SVG。下文以 `C:\Qt\6.8.3\msvc2022_64` 为例。
- 安装 Git for Windows。打开开始菜单中的 **Developer PowerShell for VS 2022**，用 `cmake --version` 和 `git --version` 确认工具可用。

## 2. 获取源码并配置

在存放项目的目录执行以下命令。已有源码时，直接进入包含顶层 `CMakeLists.txt` 的目录。这里使用 HTTPS 克隆，Windows 电脑也可以使用自己的 GitHub SSH 密钥。

```powershell
git clone https://github.com/Jasonwi/3DSurfaceWithQwt7.git
cd 3DSurfaceWithQwt7
```

把第一行替换为本机实际的 Qt 安装目录。`Test-Path` 应返回 `True`。配置时启用 examples 和 3D 模块，随后只编译曲面查看器及其依赖。

```powershell
$qt = 'C:\Qt\6.8.3\msvc2022_64'
Test-Path "$qt\lib\cmake\Qt6\Qt6Config.cmake"
cmake -S . -B build-win -G "Visual Studio 17 2022" -A x64 `
  "-DCMAKE_PREFIX_PATH=$qt" `
  -DQWT_CONFIG_BUILD_EXAMPLE=ON -DQWT_CONFIG_QWTPLOT_3D=ON `
  -DQWT_CONFIG_BUILD_PLAYGROUND=OFF -DQWT_CONFIG_BUILD_STATIC_EXAMPLE=OFF
cmake --build build-win --config Release --target qwtplot3d --parallel
```

## 3. 运行并检查显示

在同一 PowerShell 中运行。将 Qt 的 bin 加入当前会话的 PATH，可让程序找到 Qt DLL。

```powershell
$env:Path = "$qt\bin;$env:Path"
.\build-win\bin\Release\qwtplot3d.exe
```

左侧应显示高斯曲面，右侧可以选择 Jet 配色、插值着色、光照和色标。点击「导入 CSV…」，或者在命令行传入 CSV 的实际路径：

```powershell
.\build-win\bin\Release\qwtplot3d.exe "D:\Data\thickness.csv"
```

矩阵首行从第二列起为 X 坐标，首列从第二行起为 Y 坐标，其余单元格为高度。两个坐标轴均需严格单调，且各至少有两个点。修改源码后，重复上面的 `cmake --build` 命令即可。

## 4. 复制到另一台 Windows 电脑

构建目录的 `bin\Release` 中包含 EXE 和本项目的 Qwt DLL。将它们复制到独立目录，再使用同一套 Qt 的部署工具收集 Qt DLL 和平台插件：

```powershell
$dist = '.\build-win\portable'
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item .\build-win\bin\Release\*.exe, .\build-win\bin\Release\*.dll $dist
& "$qt\bin\windeployqt.exe" --release "$dist\qwtplot3d.exe"
```

将整个 portable 目录复制到目标电脑。确认其中包含 `platforms\qwindows.dll`。如果目标电脑提示缺少 VCRUNTIME 或 MSVCP DLL，安装 Microsoft Visual C++ x64 Redistributable 后重试。

以上第 2 步到第 4 步也可以自动完成：在仓库根目录执行 `.\build-portable.ps1`，脚本会自动探测 Qt、按需配置并编译 `qwtplot3d`，再运行 `windeployqt` 生成 `build-win\portable`。详细参数与示例见 `功能说明.md` 第 8 节。

## 常见配置问题

| 现象 | 检查方法 |
|---|---|
| CMake 找不到 Qt6 或 Qt6Svg | 检查 Qt 路径、MSVC 64-bit 套件及 SVG 组件是否安装。 |
| 找不到 Visual Studio 生成器或出现架构冲突 | 确认安装了 VS 2022 C++ 工具链，Qt 使用 msvc2022_64。更换套件时用新的构建目录重新配置。 |
| 提示找不到 qwtplot3d 构建目标 | 从仓库根目录配置，并确认 BUILD_EXAMPLE 和 QWTPLOT_3D 对应的选项均为 ON。 |
| 双击 EXE 提示缺少 Qt DLL 或平台插件 | 在第 3 步的 PowerShell 中启动，或按第 4 步部署完整运行目录。 |
