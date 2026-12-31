# Windows 版

息幕 Windows 版是一个托盘工具，用来阻止 Windows 自动睡眠，并按设定时间关闭显示器。电脑继续运行，键盘或鼠标活动后可以重新点亮屏幕。

## 适用范围

- Windows 10 或 Windows 11
- x64 电脑
- 托盘常驻运行
- 支持 15 分钟、30 分钟、1 小时、3 小时、自定义、跟随系统和保持屏幕常亮
- 支持当前 Windows 账户的开机自启动
- 支持立即熄屏

Windows 版不包含 Mac 的合盖处理。台式机可以使用防休眠和自动熄屏功能，笔记本电脑的合盖行为仍由 Windows 电源设置控制。

## 安装

1. 下载对应 Release 中的 `DimLid-0.2.6-windows-x64-release.zip`。
2. 解压到一个你有权限访问的文件夹。
3. 双击 `DimLid.exe`。
4. 从任务栏右下角的隐藏图标区域打开息幕菜单。

程序目前没有 Windows 开发者签名。Windows 可能显示来源提示。请先核对 Release 中的 SHA-256，再决定是否运行。程序不需要安装服务，也不需要管理员权限。

## 使用

- 第一行开关控制防休眠。
- 「开机自启动」会在当前 Windows 账户登录时自动打开息幕，并沿用上次的设置。
- 「自动熄屏」可以选择预设时间或自定义分钟数。
- 「跟随系统」让显示器关闭行为使用 Windows 当前设置。
- 「保持屏幕常亮」只保持显示器亮起，不代表关闭防休眠。
- 「立即熄屏」只关闭显示器，电脑和防休眠状态继续运行。
- 关闭防休眠后，Windows 原有的睡眠和显示器电源设置恢复接管。

如果使用 UU 远程或其他远程桌面软件，请先在目标电脑上确认远程软件本身允许在显示器熄灭后继续连接。息幕只负责 Windows 电源请求和显示器关闭计时，不负责远程软件的网络连接、登录或解锁。

## 从源码构建

Windows 源码在 [`Windows/`](../Windows/)。需要 Zig 和 Windows x64 目标支持。构建命令如下：

```sh
zig cc -target x86_64-windows-gnu -Os -s \
  -Wl,--subsystem,windows \
  Windows/DimLid.c Windows/DimLid.rc \
  -luser32 -lgdi32 -lshell32 -ladvapi32 -ldwmapi -luxtheme -lPowrProf \
  -o DimLid.exe
```

Windows 端的真实显示器熄屏和远程桌面共存行为需要在 Windows 实机验证。
