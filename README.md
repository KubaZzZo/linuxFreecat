<p align="center">
  <img src="assets/freecat.svg" width="76" alt="FreeCat">
</p>
<h1 align="center">FreeCat Linux · 自由猫</h1>
<p align="center">
  <a href="https://github.com/KubaZzZo/linuxFreecat/releases/latest"><img src="https://img.shields.io/github/v/release/KubaZzZo/linuxFreecat?logo=github&amp;label=Release&amp;color=087F70" alt="最新版本"></a>
  <img src="https://img.shields.io/badge/Ubuntu-24.04%2B-E95420?logo=ubuntu&amp;logoColor=white" alt="Ubuntu 24.04 及以上">
  <img src="https://img.shields.io/badge/DEB-amd64-306582?logo=debian&amp;logoColor=white" alt="amd64 安装包">
  <a href="https://github.com/MetaCubeX/mihomo"><img src="https://img.shields.io/badge/Core-Mihomo-087F70" alt="Mihomo 内核"></a>
</p>

<p align="center">
  自由猫的非官方 Linux 桌面客户端，使用 Mihomo 直接连接订阅节点。<br>
  <strong>一键连接</strong> · 自动测速选线 · 系统代理与 TUN · 实时流量 · 托盘控制<br>
  <a href="docs/usage.md#自定义覆写">自定义覆写</a> · 通过 SOCKS5 链式代理为指定域名固定出口 IP（2.6.0 起）
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/dark.png">
    <img src="docs/overview.png" width="510" alt="FreeCat 概览，展示套餐用量、当前线路和实时网速（模拟数据）">
  </picture>
</p>

## 安装

适用于 **Ubuntu 24.04 及以上版本的 amd64 桌面**。下载 [v2.6.0 安装包](https://github.com/KubaZzZo/linuxFreecat/releases/download/v2.6.0/freecat_2.6.0_amd64.deb) 和 [SHA-256 校验文件](https://github.com/KubaZzZo/linuxFreecat/releases/download/v2.6.0/freecat_2.6.0_amd64.deb.sha256)，在这两个文件所在的目录运行以下命令。

```sh
sha256sum -c freecat_2.6.0_amd64.deb.sha256 && sudo apt install ./freecat_2.6.0_amd64.deb
```

从应用菜单打开 **自由猫 FreeCat**，使用已有账号登录并同步有效订阅。首次登录前可在「设置 → 协议与网关」关闭默认启用的自动选线，以仅使用订阅原始入口。

[使用教程](https://github.com/KubaZzZo/linuxFreecat/blob/main/docs/usage.md) · [源码构建](https://github.com/KubaZzZo/linuxFreecat/blob/main/docs/reference.md#源码构建)
