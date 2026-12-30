# 离线存档导入、自动备份与 Manager RPC

存档导入只在 ACNH 完全关闭后运行。Manager 通过官方 `FsSaveDataFileSystem`
访问游戏标题的 Device Save，不修改 NAND、emuMMC 或分区镜像。流程采用 JKSV
验证过的离线文件替换方式；覆盖中断后的责任由用户承担，可通过自动恢复点或
重新导入手里的 ZIP 处理，Manager 不另设恢复事务。

## 输入与安全边界

Manager 读取现有导出的 ZIP 格式，不要求新增版本字段。实现支持 stored 与
Deflate 成员，拒绝加密、ZIP64、重复或大小写冲突路径、绝对路径、`..`、
非法 FAT 文件名及展开超过 100 MiB 的归档。写入前完整解压并核对每个成员的
大小与 CRC32，输入错误不会触发清空存档。

Agent 在 Device Save 根拥有的 `agent.dat`、`agent.log`、`agent.tmp` 与
`agent.bak` 不属于游戏内容。Game Agent 与 Manager 导出时省略它们；导入旧
归档时也跳过它们，并在清理存档时保留主机当前文件。因此导入不会替换小程序
连接凭据。

## 备份与导入

顶部菜单栏的“存档 / Saves”一级入口直接打开存档管理；它和状态、详情、
功能说明一起由 `L` / `R` 循环切换。页面列出 `/save-imports` 的 `*.zip`
与 `/save-backups` 的独立恢复点。
电脑浏览器可以在同一页面选择 ZIP，按 48 KiB 小块写入暂存文件，完整校验后
才进入待导入列表。电脑浏览器和小程序上传都保持暂存文件打开，每 4 MiB 才
同步一次文件系统，结束时统一落盘并校验。磁盘上的接收文件名只使用 ASCII 的
UTC 时间与随机后缀；浏览器选中的原文件名与接收时间写入 ZIP 注释，列表据此
显示原文件名和主机本地时间。

每次选择一份新文件时，“导入前备份当前存档”重置为开启。第一次确认选择
文件，第二次确认整座岛和本机所有居民都会被替换。确认后才执行：

1. 开关开启时先导出当前 Device Save；导出、写盘或读回校验失败则停止。
2. 通过官方存档文件系统替换游戏内容并提交。
3. 提示重启主机后打开游戏检查。

恢复点是完整 stored ZIP，不含 Agent 文件。文件名采用 UTC 时间与随机后缀；
不自动去重、不自动删除。从恢复点导入与普通 ZIP 使用同一流程。

## Manager RPC

Manager 打开存档导入页、确认游戏未运行并取得有效的 `agent.dat` 后，在原
Game Agent 端口 `27491` 临时监听。首次连接读入文件里的
`persistentLinkKey` 和设备身份，只使用 Manager 认证域
`ACNH-MANAGER-RPC-v1`。它不接受 `pair.*`，也不实现任何 Game Agent
运行期方法。离开导入页、进入导入确认或关闭 Manager 时监听线程停止。

首批方法为：

- `manager.info`：返回执行端角色和 `manager.*` 能力表；
- `manager.save.upload.begin`：按声明大小建立或续接一个暂存上传；
- `manager.save.upload.part`：写入一个按偏移确认的字节块；
- `manager.save.upload.finish`：完整校验 ZIP，成功后移入待导入目录。

上传永远不触发覆盖。小程序继续使用账号恢复的 Switch 地址和共同凭据，
先提示用户关闭游戏并从相册或桌面快捷方式打开 Manager；用户返回小程序并
点击继续后才建立短连接。小程序显示进度，最终备份和导入仍须在主机确认。

## 诊断日志

Manager 不改变发布版默认关闭日志的策略。启用 Manager 日志后，
`log.txt` 会记录 `save rpc:` 下的监听启停、客户端连接、上传大小与续传
偏移、约每 4 MiB 的进度、最终校验结果以及认证、存储、提交或方法错误；
本地恢复还会记录 `save import:` 的归档、是否请求恢复点、文件数、字节数和
具体错误。日志不含 `persistentLinkKey` 或存档内容。
