# ACNH-Manager 2.4.7

发布范围：ACNH 3.0.3。

## 内置 Game Agent

- 内置 Game Agent：`1.15.11`
- Agent commit：`8f49e87bc2a4`
- Agent release tag：`release-1.15.11`
- 新安装、离线安装与联网更新均使用正式签名验证过的 Agent 1.15.11

2.4.7 从 acnh-agent 的 `release-1.15.11` 标签重新构建并导入，不读取开发工作树中的
未提交改动。

## 主要变化

- 修复已经由 Agent 1.15.9 写成 schema 3 的 `agent.dat` 无法恢复配对的问题；
- 同时兼容 1.15.8 和 1.15.10 使用的 schema 2，并把新文件统一规范化为不含
  `update` 元数据的 schema 3；
- 保留 1.15.9 的 MyDesign 空槽识别修复；
- Agent 更新提示功能继续保持完全移除；
- Manager 自身安装、卸载、快捷方式、游戏安装器与更新中心流程不变。

## 升级说明

- 2.4.6 用户可从现有更新中心升级到 2.4.7；
- 已经使用 1.15.9 或 1.15.10 的已配对用户升级 Agent 后不需要重新扫码；
- 发布 Manifest 同时指向 Agent 1.15.11 与 Manager 2.4.7，Gitee 镜像和 API 正式源保持
  同一份内容；
- 支持游戏仍只有 ACNH 3.0.3。

## 验证范围

- Agent 配置了 schema 2 与 1.15.9 schema 3 的兼容回归，覆盖配对、权限和自动打开设置；
- Agent host tests、Python tests 与 `make audit` 通过；
- 发布链重新构建 Agent、派生 NPDM、导入签名发布记录并构建 Manager NRO；
- 双 Manifest 签名、NRO 内嵌内容、forwarder provenance 与版本化 NRO 自检通过；
- API 正式源上传后执行公网回读，并运行全渠道分发检查。
