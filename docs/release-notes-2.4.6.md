# ACNH-Manager 2.4.6

发布范围：ACNH 3.0.3。

## 内置 Game Agent

- 内置 Game Agent：`1.15.8`
- Agent commit：`aab5b09dc14b`
- Agent release tag：`release-1.15.8`
- 新安装、离线安装和联网更新均以获得正式签名验证的 Agent 1.15.8 为准

2.4.6 使用 acnh-agent 的 `release-1.15.8` 标签内容重新构建并导入，不读取开发工作树中的
未提交改动。

## 发布源迁移

- Manager 默认更新地址改为 `https://api.lextuo.com/acnh/releases/agent-manifest.json`
- API 正式 Manifest 使用 Agent 1.15.8，并指向 API 的版本化 Agent 与 Manager 文件
- Gitee 继续发布同一份当前版本 Manifest，但 `baseUrl` 与 `manager.url` 都指向 API
- 旧 Manager 从 Gitee 发现版本、到 API 下载 payload；2.4.6 及之后直接读取 API

两份 Manifest 都同时提供 P-256 与 Ed25519 签名。旧 Manager 继续使用 P-256 完成迁移；2.4.6
及之后只接受 Ed25519。

## 升级顺序

1. 旧 Manager 从 Gitee 镜像发现当前 Agent/Manager Manifest。
2. Manager 从 API 下载 2.4.6 NRO。
3. 2.4.6 内嵌 Agent 1.15.8，启动后改用 API Manifest。
4. 后续发布继续同步 Gitee Manifest 与 API Manifest，两者保持逐字节一致。

## 兼容性

- 支持 ACNH 3.0.3。
- 既有安装、卸载、快捷方式、游戏安装器与更新中心流程保持兼容。
- Manager 安装仍只认可正式签名、文件哈希和目标游戏 build。
- 2.4.5 及更早 Manager 仍可从 Gitee 发现并安装 2.4.6。

## 验证范围

- 从 `release-1.15.8` 标签的独立干净 clone 重新构建 Agent。
- Agent release 审计、NRO 内嵌内容、forwarder provenance 和双 Manifest 自检通过。
- Gitee 与 API Manifest 都使用 Agent 1.15.8，且文件逐字节一致。
- 两份 Manifest 的 P-256 与 Ed25519 签名均验证通过。
