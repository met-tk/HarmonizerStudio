Harmonizer Studio - Windows x64
==============================

中文说明
--------
便携版：完整解压到可写目录，运行 Harmonizer Studio.exe。请保留旁边的
portable.flag，配置、插件缓存、工作区预设与临时导出文件均保存在 Data。
更新时退出程序、替换程序文件并保留原 Data；删除便携文件夹即可移除软件。

安装版：提供中英文安装向导，仅安装到当前 Windows 用户，不需要管理员
权限。支持可选桌面快捷方式、“已安装的应用”卸载入口和开始菜单卸载入口。
新版本直接覆盖安装，保留设置与工作区预设；阻止降级与运行中升级/卸载。

卸载会删除程序文件、快捷方式、卸载注册项，以及 AppData 中的应用偏好
设置、插件扫描缓存、日志、工作区预设和 drag_export 临时 MIDI 缓存。
用户主动保存在其他位置的 .reharm 工程、MIDI、音频与 VST 插件会保留。
请勿将原始作品放进缓存目录。无法安全删除的文件、重定向目录和用户自行
存放的文件会保留并提示，避免误删。Windows 自身历史记录、第三方插件
自行写入的数据不属于本软件卸载的控制范围。

不修改 PATH，不安装服务、文件关联、音频驱动或全局 VC++ 运行库。
支持 Windows 10/11 x64；第三方插件可能有其自身运行要求。
当前构建未数字签名。正式对外发行前，应由发布者完成代码签名并确认 JUCE
等依赖的适用许可；详见 THIRD_PARTY_NOTICES.txt 与 licenses 目录。

English instructions
--------------------

Portable edition
Extract the entire ZIP to a writable folder, then run Harmonizer Studio.exe.
Keep portable.flag beside the executable. Settings, plugin caches, workspace
presets and temporary exports stay in Data beside it. To update, exit the app,
replace the program files, and keep your existing Data directory. To remove,
delete the extracted directory after saving any projects you want to keep.

Installed edition
Run the Setup executable. Installation is for the current Windows user and
does not need administrator access. The wizard supports English and Simplified
Chinese, an optional desktop shortcut, and Windows Installed Apps integration.
Install a newer version over the existing version to upgrade while retaining
settings. Downgrades are blocked; exit the app before upgrading/uninstalling.

Uninstall using Windows Installed Apps or the Start menu uninstall shortcut.
Uninstall removes installed files, shortcuts, the uninstall registration, and
application settings/caches in %APPDATA%\HarmonizerStudio, including saved
workspace presets and temporary drag-export MIDI. Projects and MIDI files you
explicitly saved elsewhere are preserved. Do not store original work in cache
directories. Unexpected user files and redirected folders are kept for safety;
the uninstaller reports cleanup it could not complete instead of deleting them.

No PATH changes, services, file associations, audio drivers or global VC++
runtime installation are required. Windows-managed history and data created
by third-party VST plugins are controlled by Windows and those plugins.

Requirements: Windows 10/11 x64. Third-party VST3 plugins may have their own
requirements. See THIRD_PARTY_NOTICES.txt and licenses for dependency notices.

This build is unsigned. A release publisher should sign the executable and
installer with their own trusted code-signing certificate before public release.
