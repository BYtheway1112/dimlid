<div align="center">

<img src="./docs/images/icon.png" width="92" height="92" alt="息幕月蚀图标">

<h1>息幕 · DimLid</h1>

**让 MacBook 合盖黑屏，继续下载、渲染和接受远程连接。**

开盖恢复原亮度，拔电默认暂停。<br>
Apple 芯片 MacBook · macOS 13 及以上 · 中文菜单栏工具

**[下载息幕 1.3.0（Apple 芯片）](https://github.com/BYtheway1112/dimlid/releases/download/v1.3.0/DimLid-1.3.0-arm64.zip)**　·　[Windows 版](./docs/windows.md)　·　[安装与授权](#安装与授权)　·　[从源码构建](#从源码构建)　·　[版本记录](https://github.com/BYtheway1112/dimlid/releases)

</div>

[![合盖后内屏亮度降到 0%，Mac 继续工作。右侧菜单的绿色圆点表示防休眠已开启。](./docs/images/cover-light.png)](./docs/images/menu.png)

<p align="center"><sub>点击图片查看实机菜单。绿点表示防休眠已开启，橙点提示暂停或异常，具体原因写在下一行。</sub></p>

## 什么时候用

| 手头的事 | 打开菜单后这样选 |
| --- | --- |
| 晚上导出一段视频，预计还要两小时 | 接好电源，选 **定时结束 → 3 小时**。给导出留点余量，到点恢复原来的休眠设置。 |
| 出门后还要接入书桌上的 Mac | 打开远程桌面软件，选 **开启防休眠**。先用另一台设备试连，再合盖离开。 |
| 想关掉屏幕，让下载继续 | 开启防休眠后选 **立即熄屏**。系统仍可能锁屏，键鼠活动可以点亮屏幕。 |
| 临时拔掉电源换个位置 | 默认拔电暂停，接回恢复。确实需要时可勾选 **使用电池时保持唤醒**。 |

合盖时，息幕尝试将**内建屏幕亮度降到 0**，保留远程桌面所需的显示会话。它不会主动关闭外接屏。远程连接还取决于网络、远控软件权限和登录状态。息幕不会代替你解锁 Mac。

## Windows 版

Windows 版提供托盘防休眠和自动熄屏功能，支持预设时间、自定义分钟数、跟随系统和保持屏幕常亮。它面向 Windows x64 台式机和笔记本，不处理 Mac 的合盖逻辑。

[查看 Windows 安装说明](./docs/windows.md) · [下载 Windows 0.2.3](https://github.com/BYtheway1112/dimlid/releases/tag/windows-v0.2.3)

> [!WARNING]
> 合盖运行时请把 Mac 放在通风的硬质桌面上。装包前请关闭防休眠，确认电脑已睡眠或关机。电池模式会增加耗电。

## 安装与授权

发行包仅做本地临时签名，**未经 Apple 开发者签名和公证**。若 macOS 拦截下载的应用，建议[从源码构建](#从源码构建)，保留系统安全设置。

1. 解压下载包，把 `DimLid.app` 拖到「应用程序」。在终端输入 `cd `（末尾留空格），将解压的文件夹拖入终端，回车。
2. 阅读 [permissions.sh](./permissions.sh)。先预览，理解权限范围后再安装。按提示输入 `install` 并完成管理员验证。

   ```sh
   zsh -f permissions.sh show
   zsh -f permissions.sh install
   ```

3. 打开息幕，接好电源，点菜单栏的月蚀图标，选择 **开启防休眠**。初次安装默认关闭。看不到图标时，再次打开应用可在光标处弹出菜单。

**权限范围**　脚本在 sudoers.d 中添加一条按用户 ID 限定的规则。此账户下的任何进程都可免密执行 `/usr/bin/pmset -a disablesleep 1` 和 `/usr/bin/pmset -a disablesleep 0`。这两条命令改变整台 Mac 的睡眠设置。授权在退出应用后仍保留，直到手动撤销。请勿在不允许此类授权的设备上安装。

<details>
<summary><b>验证效果、更新与卸载</b></summary>

开盖时运行 `pmset -g | grep SleepDisabled`。开启后应看到 1。关闭后应恢复之前的值，如果原本就是 1，请检查其他防休眠工具。建议同一时间只用一个工具管理休眠。

可勾选「登录时打开」和「保活时自动静音」。静音只作用于支持系统静音的音频设备。定时按实际截止时间结束，拔电暂停不会延长倒计时。选择「立即睡眠」后，唤醒时会按供电和剩余时间决定是否继续。

更新前开盖、关闭防休眠并退出，替换原应用。原 Umbra 用户请先退出旧版，两个版本共用偏好与恢复文件。若曾开启登录或 MCP，请检查启动项和可执行文件路径。

卸载前先开盖、关闭防休眠、退出应用。在保留的安装文件夹里运行 `zsh -f permissions.sh remove`，确认后移除规则，再删除应用。脚本只删除内容匹配的本项目规则。如已注册 Codex 工具，执行 `codex mcp remove dimlid`。

异常退出后，辅助进程会尝试恢复原设置。开盖仍黑屏时可按提高亮度键，或重新启动应用。若确认原本允许休眠、所有防休眠工具都已退出，系统仍显示 1，可用 `sudo /usr/bin/pmset -a disablesleep 0` 恢复。内屏调光依赖 macOS 非公开的 DisplayServices 接口，系统升级可能影响兼容性。

</details>

<details>
<summary><b>用 AI 开启防休眠（可选 MCP）</b></summary>

先完成上面的电源授权。将可执行文件以标准输入输出模式注册到你信任的本地客户端。以 Codex 为例，安装在其他目录时相应修改路径。

```sh
codex mcp add dimlid -- "/Applications/DimLid.app/Contents/MacOS/DimLid" --mcp-server
```

重新打开会话后，可以说「让这台 Mac 保持唤醒三小时，结束后恢复休眠」。Mac 必须仍在运行，已休眠的 Mac 无法靠本机工具自行唤醒。

| 工具 | 行为 |
| --- | --- |
| `dimlid_status` | 查询电源、开合盖和防休眠状态，不启动已退出的菜单应用。 |
| `dimlid_start` | 自动打开应用。每次调用重新计时，`minutes` 支持 1 至 10080，省略时不限时。仅在明确需要时用 `allow_battery: true` 临时允许电池供电。 |
| `dimlid_stop` | 结束防休眠。合盖或盖子状态未知时需明确确认 `confirm_closed: true`，这可能中断远程连接。 |

请检查返回的 `active`、`system_sleep_disabled` 与 `warning`。客户端可读取状态和改变电源行为，请仅连接可信客户端。

</details>

## 从源码构建

使用 Apple 芯片 Mac 和带 Swift 编译器的 Xcode Command Line Tools。尚未安装工具时先运行 `xcode-select --install`。

```sh
git clone https://github.com/BYtheway1112/dimlid.git
cd dimlid
./Tests/run.sh
./build.sh
open build
```

将生成的 `DimLid.app` 移到「应用程序」，在仓库根目录完成[安装与授权](#安装与授权)的第 2、3 步。构建与测试都不会安装系统规则。测试覆盖供电、定时、偏好和 MCP 参数，硬件合盖与远控需在目标设备验证。

## 隐私说明

息幕无需账号，不含遥测或联网更新。偏好存于本机。运行期间会在 `~/Library/Application Support/LidAwake/` 保存恢复亮度、休眠和静音所需的状态。菜单应用开启同一登录会话内的本地消息端口，其他本地进程也可以调用。MCP 需要手动接入客户端。第三方 AI 和远控软件各自处理其数据。
