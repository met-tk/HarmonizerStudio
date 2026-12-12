# Windows 发行打包

程序的“关于”窗口、Windows 文件属性和发行包统一使用根目录 `CMakeLists.txt` 中 `project(HarmonizerStudio VERSION ...)` 定义的版本号。
Windows x64 产物位于 `dist/`：便携 ZIP、安装 EXE、SHA-256 校验文件。
程序图标、安装器图标与向导品牌图均从根目录 `HarmonizerStudio.svg` 生成。

## 重新构建

运行根目录 `package.bat`，或在 PowerShell 中执行：

```powershell
./packaging/windows/package.ps1
```

脚本使用已安装的 Visual Studio 2022 C++ 工具链/CMake，不自动安装系统组件。
若已完成最新 Release 构建，可加 `-SkipBuild` 只重新打包。
MSVC 运行库静态链接；已用 `dumpbin /dependents` 确认只依赖 Windows 自带库。
便携版和安装版使用同一 EXE，安装器载荷不包含 `portable.flag` 和 `Data`。

打包工具检索过官方及 Portapps 便携方案；为使用维护中的 Inno 6，采用官方
Inno Setup 6.7.4 的 `/PORTABLE=1 /CURRENTUSER /NOICONS /TASKS=""` 模式，
仅部署到项目 `tools/innosetup-6`。不创建工具卸载注册项、文件关联、快捷方式，
不修改系统 PATH。`bootstrap-tools.ps1` 固定下载地址和发布者 SHA-256。
便携行为已对照上游 `setup.iss` 和 `isportable.iss`，本次下载 Authenticode
签名有效（Pyrsys B.V.）。工具无需全局安装。

参考：[官方便携模式说明](https://jrsoftware.org/inno-setup/documentation/topic_technotes.htm)、
[6.7.4 官方发布](https://github.com/jrsoftware/issrc/releases/tag/is-6_7_4)。
安装编译器提示未登记商业许可证；其随附 license.txt 包含使用与分发条款。
公开商业发行时由发布者确认适用许可。项目没有现成签名证书，当前产物未签名。

## 安装和升级

- 当前用户安装：默认 `%LOCALAPPDATA%\Programs\Harmonizer Studio`，无管理员提权。
- 英文/简体中文向导；开始菜单应用与卸载入口；桌面快捷方式可选。
- 正式 AppId 固定为 `{23D07A9A-147F-4D40-A19A-707D84DA42DC}`，后续版本不得更改。
- 升级沿用原安装路径和卸载清单，保留 `%APPDATA%\HarmonizerStudio`。
- 同版本可修复；低版本覆盖高版本会被拒绝。版本取安装标记和现有 EXE 的较高值。
- 拒绝覆盖便携目录、无本产品标记的非空目录或经过目录链接的路径。
- 编辑器和插件扫描子进程持有命名 mutex；运行中禁止升级/卸载，不强制结束用户进程。
- 修改 CMake 版本再构建即可生成下一版；不要手工只改安装器版本。

便携版依靠 EXE 同目录的 `portable.flag`，所有应用自有配置集中于旁边的 `Data`。
该目录不可写时明确报错退出，不回退到 AppData。升级便携版时保留已有 `Data`。
用户明确选择的工程/MIDI保存位置不受便携存储路径重定向。

## 卸载边界

安装文件由 Inno 的逐文件卸载清单管理，不对整个安装目录做递归通配删除。
卸载同时清理当前用户配置目录内的已知设置 XML、VST 缓存和日志，以及：

- `workspaces/*.xml` 工作区预设；
- `drag_export/*.mid` 自动生成的拖拽缓存（手动另存为已改为默认 Documents）；
- `scan-results/*.xml` 插件扫描临时结果；
- 已知配置文件原子写入遗留的十六进制临时文件、存储可写性探针。

空目录随之删除。安装器不创建 PATH、服务、驱动、文件关联或全局运行库。
`.reharm` 工程、用户主动保存的 MIDI/音频、第三方 VST 安装目录均不清理。
用户额外放入配置/安装目录的文件会保留；重定向路径、被锁定或受保护的数据
不会强删，卸载器提示清理未完成。正常受控数据路径已验证卸载后不存在。
Windows 的预取/兼容性/历史记录和第三方插件私有数据不能作为应用卸载可控项保证清除。

## 验证

运行 `./packaging/windows/test-package.ps1`。测试只编译并运行隔离版安装器：
独立 AppId，路径固定到项目 `build/package-tests-时间/sandbox`，禁用注册表、
快捷方式和安装后启动；不会把正式安装版装进当前用户环境。

测试覆盖：首次安装、同版本修复、模拟较高版本元数据升级、配置保留、降级拒绝、
运行中升级/卸载拒绝、卸载自有数据零残留、用户工程与 MIDI 保留、便携目录及
无关非空目录保护、解压后的 ZIP 存储自检。升级测试复用当前 EXE，测试的是
安装器版本迁移和清理逻辑，不模拟未来程序内部数据格式迁移。

### 0.1.1 发行验证

- 安装包的 32 项隔离测试全部通过。从便携 ZIP 解压出的程序通过 12 组共 750 项自检。
- 另用 0.1.0 和 0.1.1 的实际程序文件，在相同的隔离安装目录做覆盖升级。安装前后分别核对了程序的 SHA-256，升级保留了主题设置、工作区预设、工程和 MIDI 样本。卸载后，用户工程和 MIDI 样本仍在。
- 程序的“关于”窗口、Windows 文件属性、安装器和包内版本文件均为 `0.1.1`。增量构建会重新生成 Windows 版本资源。
- 测试使用隔离版安装器，未在主机运行正式安装向导，也未验证真实的注册表、开始菜单快捷方式或多屏 DPI 切换。发行包未做数字签名。
