# ACNH-Manager 2.5.0

发布范围：ACNH 3.0.3。

## 内置 Game Agent

- 内置 Game Agent：`1.17.0`
- Agent commit：`3d26279a5674`
- Agent release tag：`release-1.17.0`
- 新安装、离线安装与联网更新均使用正式签名验证过的 Agent 1.17.0

2.5.0 从 acnh-agent 的 `release-1.17.0` 标签重新构建并导入，不读取开发工作树中的
未提交改动。

## 主要变化

- 功能说明页改为关系图与流程图，说明动森游戏、Game Agent、ACNH-Manager 和
  《森友物码册》的分工，并概览聊天码入包、我的设计、岛屿清洁、铃钱与时间等能力；
  页面继续提供小程序码，并补充网页版指南入口。
- Manager 现在把“控制台已安装的游戏构建”和“内存中仍在运行的旧进程”分开判断。
  升级包已经安装到受支持的 ACNH 3.0.3、但旧版本仍在运行时，首页不会再误报
  “游戏版本不受支持”，而是提示先关闭游戏；真正写入 Game Agent 文件前仍会再次
  查询运行进程，避免写入错误目标。
- 内嵌 Agent 1.17.0 新增 `album.delete`，允许《森友物码册》在用户确认后永久删除
  当前游戏相册中的截图、录像或额外录像。删除前会按当前游戏和用户范围重新枚举，
  只接受精确文件名与 `confirm: true`，且拒绝删除正在传输的条目。
- Agent 1.17.0 的 MyDesign 显式计划槽位支持同内容幂等复用：首次写入成功但实时
  穿戴因游戏状态变化失败时，用户原地重试会复用目标槽并继续穿戴，不再误报槽位
  已占用；写入前也会先拒绝玩家忙碌或临时预览中的操作。

## 权限与兼容性

- `album.delete` 需要系统相册访问器权限 `caps:a`。1.17.0 的正式 `main.npdm` 在
  ACI 与 ACID 的 SAC 中同时追加该权限；它扩大了 ACNH 进程的安全边界，根目录白名单、
  精确文件名匹配与确认检查属于 Agent 软件策略，不是系统隔离。
- 删除相册条目是永久操作，没有回收站或撤销；普通 `file.*` 接口仍保持只读。
- RPC 协议版本与 Boot Status ABI 仍为 3；`agent.dat` schema、配对和认证协议不变，
  已配对用户升级后不需要重新扫码。
- 支持游戏仍只有 ACNH 3.0.3（Build ID
  `FF1D1C05670DB6021C85B624A710B963`）。

## 升级说明

- 2.4.7 及更早用户可从现有更新中心升级到 2.5.0；
- Agent 1.17.0 更新了 `main.npdm`，安装完成后需要关闭并重新启动 ACNH，
  新权限与 Agent 能力才会生效；
- 发布 Manifest 同时指向 Agent 1.17.0 与 Manager 2.5.0，Gitee 镜像与 API
  正式源保持同一份内容。

## 验证范围

- Manager host tests、文案顺序检查与固定 devkitA64 release 构建通过；
- Agent host tests、158 个 Python 测试与 `make audit` 通过；
- Agent 的相册删除在加入 `caps:a` 的 ACNH 3.0.3 上完成截图与录像实机验证；
- 发布链重新构建 Agent、派生 NPDM、导入签名发布记录并构建 Manager NRO；
- 双 Manifest 签名、NRO 内嵌内容、forwarder provenance 与版本化 NRO 自检通过；
- API 正式源上传后执行公网回读，并运行全渠道分发检查。
