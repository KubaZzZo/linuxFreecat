# FreeCat Linux · 自由猫

适用于 Linux 桌面的非官方自由猫客户端。使用 Linux 版 [Mihomo](https://github.com/MetaCubeX/mihomo) 直接连接订阅节点，无需运行 Windows 客户端。界面使用 C++17 和 GTK 3 构建。

[![下载最新版](https://img.shields.io/github/v/release/KubaZzZo/linuxFreecat?style=for-the-badge&label=%E4%B8%8B%E8%BD%BD%E6%9C%80%E6%96%B0%E7%89%88&color=087F70)](https://github.com/KubaZzZo/linuxFreecat/releases/latest)
[![直接下载 v1.6.0 DEB 安装包](https://img.shields.io/badge/DEB-v1.6.0%20amd64-087F70?style=for-the-badge&logo=ubuntu&logoColor=white)](https://github.com/KubaZzZo/linuxFreecat/releases/download/v1.6.0/freecat_1.6.0_amd64.deb)
[![下载 v1.6.0 源码包](https://img.shields.io/badge/Source-v1.6.0-475569?style=for-the-badge&logo=github&logoColor=white)](https://github.com/KubaZzZo/linuxFreecat/releases/download/v1.6.0/FreeCat-native-source-1.6.0.tar.gz)

**Ubuntu 24.04 及以上 · amd64**　[安装与校验](#安装) · [快速上手](#快速上手) · [历史版本](https://github.com/KubaZzZo/linuxFreecat/releases) · [反馈问题](https://github.com/KubaZzZo/linuxFreecat/issues)

## 主要功能

- **一键连接**　登录后同步订阅，在概览查看套餐余量和实时网速，按需开启系统代理或 TUN。
- **[自动选线](#自动匹配可用节点)**　优先保留当前可用节点，连接失败时并行测速，从通过检测的候选中选择延迟最低的节点。
- **[后台检测与重连](#后台检测与自动重连)**　启用自动选线并连接后，每分钟检测当前匹配节点。连续两次失败时重新选线，内核意外退出时自动重连。
- **托盘控制**　收起窗口后继续运行，可从托盘连接、断开或取消重连。

![浅色模式下的客户端概览](docs/overview.png)

<details>
<summary>查看深色模式</summary>

![深色模式下的客户端概览](docs/dark.png)

</details>

截图使用示例账号及模拟数据。使用时需自备账号和有效订阅。

## 安装

当前预编译包面向 **Ubuntu 24.04 及以上的 amd64 桌面**。请先用 `dpkg --print-architecture` 确认架构。其他发行版或 ARM64 设备可参考[源码构建](#源码构建)。

下载 [v1.6.0 安装包](https://github.com/KubaZzZo/linuxFreecat/releases/download/v1.6.0/freecat_1.6.0_amd64.deb) 和 [SHA-256 校验文件](https://github.com/KubaZzZo/linuxFreecat/releases/download/v1.6.0/freecat_1.6.0_amd64.deb.sha256)，放在同一目录。以下命令会先校验文件，通过后再安装或升级。

```sh
sha256sum -c freecat_1.6.0_amd64.deb.sha256 && sudo apt install ./freecat_1.6.0_amd64.deb
```

安装后从应用菜单打开 **自由猫 FreeCat**，或在终端以普通用户运行 `freecat`。首次使用需要联网获取网关、订阅、内核和规则库。

## 快速上手

1. 使用已有账号登录，等待订阅同步和内核启动。
2. 在「节点」中手动测速并选择节点，或在「设置 → 协议与网关」启用[自动选线](#自动匹配可用节点)。自动选线默认关闭，请确认信任内置入口后再启用。
3. 回到「概览」，选择规则或全局模式，点击「一键连接」。需要后台运行时，点击「收至托盘」。
4. 用完后点击「断开连接」，或者从托盘菜单退出程序。

## 功能一览

| 页面 | 可用操作 |
| --- | --- |
| 概览 | 查看套餐用量、到期日和最近 60 秒的网速，切换系统代理、TUN 和代理模式 |
| 节点 | 搜索节点、查看协议、单点或整组测速、按延迟排序 |
| 设置 | 启用自动选线、重新优选节点、诊断网络，调整端口与主题，更新内核和 Geo 数据 |
| 日志 | 筛选、搜索、暂停滚动及复制客户端事件 |

## 使用注意事项

- 登录后同步订阅并启动 Mihomo。优先使用 PATH 中的 mihomo，其次使用当前用户数据目录里的内核。缺少时自动从 GitHub 下载官方 v1.19.35，核验压缩包 SHA-256 后解压。首次下载还需要访问 MetaCubeX 的四个 Geo 资源。桌面包不包含内核或规则库。
- 再次打开会恢复登录态并自动启动内核，有本地订阅时先加载节点再同步。系统代理和 TUN 仍需按需开启。概览页的模式、系统代理与 TUN 会立即应用。端口或局域网设置需在设置页点击「应用」。开启局域网会开放未认证代理，仅在可信网络使用。策略组支持测速，选择器组可以切换节点。
- 默认混合端口 7890。Mihomo 的控制器仅监听 127.0.0.1:9090，使用随机密钥。关闭窗口会停止本程序启动的内核。断开或正常退出时，客户端会逐项恢复接管前的系统代理设置，保留运行期间手动修改的值。快照只保存在内存中，强制结束进程后请检查系统代理。GNOME 需要 gsettings，KDE 需要同版本的 kreadconfig 和 kwriteconfig（5 或 6）。
- 使用 COS 公布的 HTTPS 域名及原始订阅地址，不跳过证书检查。遇到访问控制拒绝时请联系服务商。订阅下载使用配置的 `subscribe_user_agent`（默认 `FlClash`，仅用于订阅下载），按响应正文而非 `Content-Type` 判断是否为网页。保留有效的原始正文，去除 BOM 和正文首尾空白，不改写响应头。默认 24 小时刷新，可由订阅响应调整。密码只在当前进程中用于 401 重登一次，重启后登录失效请退出账号再登录。
- 沿用 XDG 路径 ~/.config/freecat-linux 和 ~/.local/share/freecat-linux。登录令牌和订阅包含敏感信息，请勿分享。退出账号会移除令牌及两份订阅 YAML。
- TUN 默认关闭。需要 /dev/net/tun 和管理员授予内核 cap_net_admin 能力。只对已核验、限制可执行用户的受信任内核授权。若管理员将其安装在 /usr/local/bin/mihomo，可执行 sudo setcap cap_net_admin,cap_net_bind_service=+ep /usr/local/bin/mihomo。请勿用 root 启动图形界面。

## 一键连接、流量与托盘

- 一键连接沿用当前模式和节点，默认开启系统代理。概览页的 TUN 开关控制当前连接，并记住选择。设置页的「一键连接优先使用 TUN」只影响下次连接，重启客户端不会自动接管网络。断开时会停止内核并恢复系统代理。连接状态只表示本地转发已启用，直连模式仍然直连。
- 缓存无法解析或未通过内核配置检查时，客户端会重新请求订阅。下载失败、返回网页或新配置校验失败时均保留原文件。同步失败后默认 15 分钟再试，也可以手动刷新。
- 生成运行配置时默认开启 TCP 并发连接（`tcp-concurrent`）和统一延迟（`unified-delay`）。订阅中明确设置的 `true` 或 `false` 优先，原始订阅文件保持不变。
- 运行配置保留订阅节点参数和 DNS 服务器顺序。有 DNS 配置但缺少 `use-system-hosts` 时补为 `true`。订阅的 `dns.listen` 也会保留，若监听所有网卡，其他设备可能访问 DNS 服务。请核对订阅来源和监听地址。
- TCP 保活间隔默认 30 秒，未配置嗅探时默认关闭。生成器写入 `experimental.QUICGoDisableECN: true`，开启 TUN 时写入 IPv6 地址 `fdfe:dcba:9876::1/126`。具体选项是否生效取决于内核版本。
- 查询套餐遇到临时网络错误或 HTTP 502、503、504 时，会排除故障网关，重新发现并最多换一次网关。登录仅在域名解析或连接建立失败时自动换网关。上次成功的网关只有仍在当前列表中才会被优先探测。订阅下载始终使用服务端返回的 HTTPS 域名地址。遇到 403 或 567 请联系服务商确认权限与地址。
- 实时曲线每约 2 秒采样一次，展示最近 60 秒的上传和下载速率，两条线共用自动缩放的纵轴。停止内核后清空曲线。
- 支持 AppIndicator 的桌面会显示托盘图标，可在菜单中显示窗口、连接、断开或退出。「收至托盘」保持后台运行，右上角窗口关闭按钮仍会退出。无托盘支持时「收起」最小化窗口。部分 GNOME 桌面需要启用 AppIndicator 扩展。
- 拖动概览等页面标题可移动窗口，双击可最大化或还原。拖动右下角可调节大小。中文使用 Noto Sans CJK SC。Debian 包依赖 fonts-noto-cjk、libayatana-appindicator3-1 和 libcairo2。

## 桌面界面

- 概览页显示当前策略组的选中项、套餐用量及到期时间。点击延迟触发后台测速。首个测速地址未取得有效延迟时，客户端会改用备用地址再测一次。超时不会阻止切换模式。概览每 15 秒读取一次内核已有的延迟记录。点击端口复制终端命令。
- 节点页每页显示最多 30 个节点，可跨页按名称搜索，支持按延迟升序排列。点击延迟测单个节点，点击可选择的节点名称切换。自动策略组由内核决定选中项。
- 设置页可保存协议字段和主题偏好，默认跟随 GTK 主题。登录信息只应发送给可信服务。
- 日志页保留最近 500 条客户端事件，仅保存在本次会话中。暂停时仍记录新事件，复制使用当前筛选条件。

## 启动、诊断与支持

- 「设置」中的「登录桌面时启动」和「启动后自动连接」默认关闭，分别控制桌面登录时启动已安装的 /usr/bin/freecat 和订阅同步成功后自动连接。自启动文件位于用户配置目录的 autostart/freecat-linux.desktop。卸载前可取消勾选。
- 从休眠唤醒后，客户端检查此前运行的内核，尝试恢复已退出的内核和原连接方式，并在原先已连接时刷新订阅。手动停止后不会因唤醒而启动。
- 开启本地转发后，概览通过混合端口检查 Google 和 Cloudflare 的 HTTPS 204 响应。结果仅代表当前规则下这两个地址的连通性。「协议与网关」中的「网络诊断」还能检查 COS、当前网关、本地订阅和控制器。
- WSL 中如能通过 127.0.0.1:7892 访问 Windows 自由猫，可在节点页选中手动策略组，再到「协议与网关」启用临时转发。请先确认端口由可信代理占用。该组流量会交给 Windows 代理处理，仅支持规则模式、关闭局域网和 TUN 的场景。点击「恢复订阅线路」可撤销，重载配置或重启后失效。转发成功不代表订阅节点可用。
- 「服务与支持」按启动时取得的 COS 配置显示入口。登录后可按需读取公告、已有邀请链接、流量明细或工单。选择已有工单可查看对话并回复，选择「新建工单」可填写主题和内容。只有点击「发送工单」才会提交，不自动重发。客服链接由系统默认应用打开。服务商可能不支持部分 V2Board 接口。

### 自动匹配可用节点

在「设置 → 协议与网关」点击「启用自动选线」，核实入口来源后点击「信任并启用」。功能默认关闭。安装包内置自由猫 3.1.0 快照中的 121 条线路信息，不含账号、密码、订阅链接、流量或套餐到期提示。无需另装 Windows 客户端或复制快照文件。

- 启用后，名称、端口、SNI、UDP 和证书校验设置均匹配的 Trojan 节点使用内置域名。认证信息仍取自当前订阅，匹配的入口会收到认证信息。关闭证书校验时尤其需要确认入口可信。
- 一键连接时先检查当前匹配节点，可用就保留。否则每个入口并行测试一个候选，选择本轮通过 HTTPS 204 测速且延迟最低的节点。首轮全部失败时换测速地址，并尽量换同入口的其他节点重试。显示的匹配数表示配置相符的数量，不代表全部在线。
- 在「协议与网关」点击「重新优选」可跳过保留当前节点的步骤。已连接时刷新订阅会重新匹配。规则模式使用唯一匹配的手动策略组，全局模式使用 GLOBAL。直连模式、临时 Windows 转发不参与选线。
- 没有候选通过时会提示失败。可手动重试，或点击「关闭自动选线」恢复订阅入口。客户端记住本次信任的清单，退出账号或清单内容变化后需重新确认。

### 后台检测与自动重连

启用自动选线并连接系统代理或 TUN 后，客户端在运行期间执行检测。收起到托盘后仍然有效。默认由 Linux 版 Mihomo 直接连接节点，只有主动开启「WSL 临时转发」才会转交给 Windows 客户端。

- 每 60 秒通过当前匹配节点访问 Google 的 HTTPS 204 地址。首次失败后等 10 秒，换用 Cloudflare 复查。连续失败才重新选线，候选均不可用时保留原选择，下一轮继续检测。手动选择的未匹配节点不参与周期测速。
- 如果 Mihomo 意外退出，客户端先恢复桌面代理设置，3 秒后尝试按原来的系统代理和 TUN 状态重连。失败后依次等待 10 秒、30 秒、60 秒，此后每 60 秒再试。等待期间可从概览或托盘点击「取消重连」。
- 手动断开、退出账号、关闭自动选线或退出客户端会停止检测和重试。直连模式和 WSL 临时转发不使用这套重连逻辑。重连不保证已有的 TCP 连接不中断。

### 用可信快照临时切换 Trojan 入口

如果订阅节点连接超时，且手头有同一服务商、同一套餐的可信 YAML 快照，可以退出客户端后在仓库根目录运行以下命令。快照应包含顶层 `proxies` 列表，密码可以脱敏。

```sh
FREECAT_ENDPOINT_SNAPSHOT=/path/to/config.redacted.yaml ./build/freecat
```

客户端启动时读取一次快照。仅当 Trojan 节点的名称、端口、SNI、UDP 和证书校验设置都一致时，才会在生成运行配置时替换 `server` 域名。快照中的密码、规则和控制器设置均不会导入。未匹配的节点保留订阅入口。该功能不改写原始订阅，在本次进程内刷新订阅时也会重新匹配。外部快照优先于内置清单，仅替换域名。退出客户端后不带该变量启动即可恢复之前的设置。

**仅使用自己核实过的快照。** 匹配的入口会收到当前节点的认证信息。尤其当订阅设置了 `skip-cert-verify: true` 时，字段匹配不能证明入口归属。快照过期或入口不可用时，请恢复订阅入口。

## 上游提示与更新

启动时从 COS 读取 UpdateUrl，在后台检查一次。优先读取 platforms.linux 的字段，缺失时回退到顶层。远端版本不同于基线时显示可关闭的文字横幅。检查失败静默忽略，关闭横幅只影响本次运行。客户端不会自动安装上游客户端。

关闭程序后编辑 ~/.config/freecat-linux/settings.json（若设置了 XDG_CONFIG_HOME 则使用该目录）。保留已有字段，修改后重新启动。首次运行会补齐以下默认值。

```json
{
  "protocol_baseline": "3.1.0",
  "cos_config_url": "https://flmain-1326556767.cos.ap-guangzhou.myqcloud.com/ConFigOss.json",
  "custom_hosts": [],
  "subscribe_user_agent": "FlClash",
  "component_update_days": 0
}
```

- custom_hosts 是服务方授权的 HTTPS 网关域名数组。按顺序优先检查，再使用 COS 列表。网关会收到登录信息或令牌，请只使用可信地址。始终验证证书，收到访问拒绝不会绕过拦截。subscribe_user_agent 仅用于订阅下载。
- 「更新内核」检查 MetaCubeX/mihomo 最新稳定版，校验官方 SHA-256 和版本号。有本地配置时运行内核配置检查。内核更新成功后优先使用用户数据目录中的托管版本，不改系统 PATH 下的文件。新文件不会继承 TUN 授权，使用前请核查权限。
- 「更新规则库」从 MetaCubeX/meta-rules-dat 的 latest 标签检查四份 SHA-256，变更文件全部通过验证后才替换。内核及规则库均在下次启动内核时生效。内核运行时下载优先使用本地混合端口，连接失败时使用默认网络。
- 定期更新默认关闭。勾选后按 7 天检查，可通过 component_update_days 设置 1 至 365 天，0 为关闭。仅在客户端运行时生效，首次开启且没有成功记录时立即检查。两类组件分别计时，失败一小时后重试。GitHub API 限流时可稍后手动重试。

## 常见问题

- **没有托盘图标**：检查桌面是否支持 AppIndicator。没有托盘时「收起」会最小化窗口。
- **连接失败**：先检查本地端口是否已被占用，再查看「日志」。如果 GitHub 下载受限，请确认网络可达后重试。
- **提交问题**：请附上发行版、桌面环境、客户端版本和复现步骤。截图与日志请先遮盖邮箱、令牌、订阅链接及节点信息，切勿上传账号文件或完整配置。

## 项目结构

| 目录 | 内容 |
| --- | --- |
| [src](src/) | C++ 客户端、GTK 界面、内核管理与组件更新 |
| [assets](assets/) | 桌面启动项和应用图标 |
| [tests](tests/) | 单元测试、内核集成测试与窗口测试 |
| [scripts](scripts/) | Debian 安装包和源码包构建脚本 |
| [docs](docs/) | 界面截图 |

## 源码构建

支持 Linux x86_64 和 aarch64。GTK 提供桌面控件，libcurl 负责 HTTPS，libyaml 和 json-c 解析配置及接口响应。

```sh
sudo apt install build-essential pkg-config libgtk-3-dev libayatana-appindicator3-dev libcairo2-dev fonts-noto-cjk libcurl4-openssl-dev libyaml-dev libjson-c-dev
make freecat tests
./build/tests
./build/freecat
# 可选，生成 Debian 安装包和源码包，输出到 dist/
make package
```

## 隔离集成测试

### 离线 Trojan 链路

安装 Python 3、OpenSSL、curl 并准备本地 Mihomo，确保控制器端口 9090 空闲。在仓库根目录运行 `make tests && python3 tests/local-route.py`。测试会在临时目录生成证书和模拟订阅，经过 Linux 客户端与 Mihomo 的手动策略组访问本机模拟上游，校验 TLS、Trojan 请求目标和随机响应。测试不使用真实账号，也不验证服务商节点的可达性。

### 内核与窗口测试

需联网下载内核与 Geo 数据，或预先放在测试数据目录下。窗口测试需要 xvfb、xauth、dbus-run-session 和中文字体。下列命令只在子 shell 中切换 XDG 目录。

```sh
make tests ui-check
(
  export FREECAT_TEST_HOME="$(mktemp -d)"
  export XDG_CONFIG_HOME="$FREECAT_TEST_HOME" XDG_DATA_HOME="$FREECAT_TEST_HOME"
  ./build/tests --core && GDK_BACKEND=x11 dbus-run-session -- xvfb-run -a ./build/ui-check
)
```

测试使用本地直连组、示例套餐和模拟曲线数据，生成 login-check.png 和 panel-check.png，不登录真实账号。
