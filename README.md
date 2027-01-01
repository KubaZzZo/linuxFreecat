<p align="center">
  <img src="assets/freecat.svg" width="76" alt="FreeCat">
</p>
<h1 align="center">FreeCat Linux · 自由猫</h1>
<p align="center">
  自由猫的非官方 Linux 桌面客户端，基于 Mihomo，支持系统代理和 TUN。
</p>
<p align="center">
  <a href="https://github.com/KubaZzZo/linuxFreecat/releases/latest"><img src="https://img.shields.io/github/v/release/KubaZzZo/linuxFreecat?logo=github&amp;label=Release&amp;color=087F70" alt="最新版本"></a>
  <img src="https://img.shields.io/badge/Ubuntu-24.04%2B-E95420?logo=ubuntu&amp;logoColor=white" alt="Ubuntu 24.04 及以上">
  <img src="https://img.shields.io/badge/DEB-amd64-306582?logo=debian&amp;logoColor=white" alt="amd64 安装包">
  <a href="https://github.com/MetaCubeX/mihomo"><img src="https://img.shields.io/badge/Core-Mihomo-087F70" alt="Mihomo 内核"></a>
</p>
<p align="center">
  <a href="#安装"><strong>下载安装</strong></a> · <a href="docs/usage.md">使用教程</a> · <a href="docs/reference.md#源码构建">源码构建</a>
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/dark.png">
    <img src="docs/overview.png" width="510" alt="FreeCat 概览，展示套餐用量、当前线路和实时网速（模拟数据）">
  </picture>
</p>

- **一键连接**　自动测速选线，也可手动切换节点，在托盘中控制连接。
- **按域名分流**　为指定网站选择 SOCKS5 出口，按需开启 [OpenAI 域名规则自动更新](docs/usage.md#openai-域名规则)。
- **检查出口**　对比[网页请求与加密 DNS 查询的出口 IP](docs/usage.md#住宅-ip-与-dns-出口检测)，确认两者是否一致。

## 安装

适用于 **Ubuntu 24.04 及以上版本的 amd64 桌面系统**。首次使用需要自由猫账号和有效订阅。

将 [v2.8.0 安装包](https://github.com/KubaZzZo/linuxFreecat/releases/download/v2.8.0/freecat_2.8.0_amd64.deb) 和 [SHA-256 校验文件](https://github.com/KubaZzZo/linuxFreecat/releases/download/v2.8.0/freecat_2.8.0_amd64.deb.sha256) 下载到同一目录，在该目录打开终端运行以下命令。校验通过后才会开始安装。

```sh
sha256sum -c freecat_2.8.0_amd64.deb.sha256 && sudo apt install ./freecat_2.8.0_amd64.deb
```

从应用菜单打开 **自由猫 FreeCat**。若只想使用订阅原始入口，请在首次登录前到「设置 → 协议与网关」关闭默认启用的[自动选线](docs/usage.md#首次连接)。

在「概览」点击「登录并同步」，同步完成后点击「一键连接」。
