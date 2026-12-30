# 架构

## 1. 职责

ACNH-Manager 是 `acnh-agent` 的安装器:识别控制台上游戏的实际构建,把对应 payload 写入 SD 卡,
并给出安装状态、失败原因与卸载回滚。它还为游戏关闭后的存档导入提供官方 Device Save 入口、
可选的前置备份和恢复点管理;不参与游戏运行期的任何行为。

## 2. SD 布局(对外契约)

| 路径 | 内容 |
|---|---|
| `/switch/ACNH-Manager/acnh-manager.nro` | 应用本体 |
| `/switch/ACNH-Manager/state.json` | 安装记录:agent 版本、写入的文件与 sha256、时间 |
| `/switch/ACNH-Manager/settings.json` | 用户设置(界面语言、安装目标存储 `sd` / `nand`) |
| `/switch/ACNH-Manager/save-backups/*.zip` | 每次由用户选择创建的完整存档恢复点；UTC 时间加随机后缀，不含 Agent 自有文件 |
| `/switch/ACNH-Manager/save-imports/*.zip` | 已通过结构、大小与 CRC 校验的待导入存档；浏览器和小程序先写 `.part`，完成后原子改名 |
| `/switch/ACNH-Manager/log.txt` | 本次运行的日志(含失败原因)。每次启动截断重建;文件本身没有时长或大小上限,日志页只读取末尾 512 KiB。**开发构建一律写;发布构建只在卡上有下面那个开关文件时才写** —— 每行日志是一次"开→写→flush→关",一次启动约 2.2 s,发布件默认不为没人看的日志付这笔钱(`source/log.hpp` 的 `LogWanted`) |
| `/switch/ACNH-Manager/log-history.log` | 跨多次启动追加的历史日志。目前没有轮转、时长或大小上限 |
| `/switch/ACNH-Manager/log-on` | 日志开关(空文件即可,内容不看):决定发布构建的启动初态；日志页按 `Y` 创建并立即开启，按 `X` 删除并立即关闭 |
| `/switch/ACNH-Manager/spike.log`、`spike-history.log` | M0 环境探测输出(仅 spike 构建产生) |
| `atmosphere/contents/01006F8002326000/exefs/subsdk9` | agent 模块(跨构建共享) |
| `atmosphere/contents/01006F8002326000/exefs/main.npdm` | 按游戏构建派生的 NPDM(每个构建一份) |
| `atmosphere/contents/01006F8002326000/exefs/acnh-agent.version` | 安装记录侧车 |

不写 `SHA256SUMS`;卸载**按记录里的路径删除,不再校验 sha256**(玩家手工改过的文件也要能删掉:
拒删比误删更伤用户),每个条目都会尝试,删不掉的汇总成一条原因返回;目录为空时才删除目录。
两阶段安装在启动时清理 `.acnh-` 家族的崩溃残留(见 §4)。

设置与安装记录**分开存**:`state.json` 是安装记录,卸载会删掉它;界面语言必须活过卸载,所以
它有自己的文件(`ui::Settings` 负责 `settings.json` 的解析/序列化,主机测试钉住往返)。文件缺失
时,首次启动读取主机系统语言:中文语言族选简体中文,其他可用系统语言选 English,并把结果写入
`settings.json`;系统语言读取失败也选 English。之后始终使用玩家保存的选择。文件读不动不是错误
—— 用默认值,原因写进 `log.txt`。

agent 安装遇到目标目录里已有的非本应用 `subsdk9` / `main.npdm` 时**直接覆盖,不向用户弹确认,
也不保留旧文件备份**。安装事务内部的临时文件与 `.acnh-old` 只用于失败回滚，成功提交后会删除。

### 2.1 写盘错误码:`0xD401` = 内核 `InvalidMemoryState`

解码:libnx 的 `MAKERESULT(Module_Kernel=1, 106)` = `1 | (106 << 9)` = `0xD401`
(`src/libnx/nx/include/switch/result.h` 里 `KernelError_InvalidMemoryState=106`),**不是** fs
自己的 `PathAlreadyExists`(`0x402`,Atmosphere `fs_results.hpp` 里 desc=2)。也就是说:调用本身
合法,但**内核认为这次内存操作的当前状态不对**。

真机上这个码来自三种情形,前两种是"目标已经在那儿了",第三种是最坑的:

1. `mkdir` 一个**已存在**的目录;
2. 备份/落位时 rename 的目标**已存在**(FAT 上 rename 不能覆盖);
3. **路径字符串贴着映射末尾**,导致 IPC 窗口伸进未映射页(2026-09-18 定位,详见第 4.2 节)——
   这一种看起来像"fs 会话失联",实际是缓冲区位置问题。

因此写盘层的规则是:**不要用错误码猜语义**。建目录失败先查目录是否真的在;备份/落位失败先查
源与目标的实际状态;并且整次安装走两阶段提交(先全部写临时文件并校验,再统一 rename 落位,失败
整体回滚),这样即使遇到未记录的结果码,也不会把用户留在"半装"状态。回滚本身也不能靠错误码:
FAT 上 rename 不能落在**已存在**的路径(新文件正躺在那里),所以恢复备份前必须先删掉目标,否则
rename 静默失败、备份留在原地(真机实测见 `docs/device-acceptance.md` 的故障注入一节)。

## 3. 版本识别与 payload 选择

真机实测(见第 5 节)确认 `fsp-ldr` 对普通自制程序不可用,所以判据是下面这条链;为什么宁可
fail-closed 也不用"最接近的匹配",理由见第 6.2 节里每种状态的处理方式:

```text
① ns   nsListApplicationContentMetaStatus(01006F8002326000)
        → 是否有 Application(基础游戏)/Patch 条目;Patch 的 version(期望 2228224)与所在
          storage(内置用户存储=4 或 SD=5;精确值驱动 ②)
② ncm  ncmOpenContentMetaDatabase(① 给出的 Patch 存储) +
        GetLatestContentMetaKey(01006F8002326800) + ListContentInfo
        → 更新标题的 content meta:version 必须 == 2228224、type == Patch(0x81);
          其内容表中 type=1(Program)的 content id 必须 == E10617820DB06889E1638499478DA0DE
          (NCA 内容哈希,内容级指纹:与构建一一对应,与主机无关)
③ (可选,游戏进程存在时)dmnt:cht → main 模块 ModuleId(期望 FF1D1C05…),用于识别旧进程
④ 最终防线:agent 自身的代码指纹 fail-closed
```

- ①+② 是安装门控(游戏不需要运行,相册 applet 模式即可)。它们回答的是“控制台上已安装的
  build 是否受支持”。
- ③ 不是兼容性门槛。玩家可以在旧版本仍运行时装完升级包;此时磁盘上是受支持的 3.0.3,内存里仍
  是旧 build,`dmnt:cht` 的 ModuleId 自然不同。门控仍须判为 `Supported`，只记录
  `running_build_mismatch` 并提示关闭游戏。把这里判成版本不支持，会让首页错误地说“当前安装的
  动森游戏版本不受支持”，实际却是安装包已经正确、旧进程还没退出。
- 真正写 Game Agent 文件前会重新查询目标游戏进程及 `main` ModuleId；旧 build 仍在运行就不写盘，
  并提示关闭游戏后重试。运行中的已是同一个受支持 build 时，维持原有行为：可以写文件，但安装后
  仍要重新启动游戏才会加载新的 `exefs` 覆盖文件。
- `(titleId, version, content id)` 命中 manifest 的 `games[]` 条目 → 安装该条目列出的文件。
- `subsdk9` 跨构建共享,`main.npdm` 按构建各一份;未命中条目或读取失败默认拒绝安装。
- `fsp-ldr`/`OpenCodeFileSystem` 路线在实测中被拒(细节见第 5 节),不再作为依赖。
- 注意区分两个 content id:`ncm` 里更新标题(type=1)的 `E1061782…` 才随构建变化;
  `lr` 解析 base title id 得到的 `80CBC793…` 是**基础标题 1.0.0 的 Program NCA**(version 0),
  对所有更新版本都一样,不能用作门控(实测确认)。

### 3.1 "有游戏"与"什么版本"是两个问题

门控需要两个独立事实,混在一起就会得出错误结论:

**"这台机器上有这个游戏"由 ① 的 Application 条目决定,不由版本号决定。** 只装了基础版
(没有更新包)时,Application 条目的 version 就是 **0** —— 0 是一个版本,不是"没有游戏"。
曾经首页把 `version != 0` 当作"检测到游戏"的条件,于是"删掉 3.0.3 更新包、只剩 1.0.0"的机器
被首页报成"没有找到《集合啦!动物森友会》"(详情页的检测结果却正确地写着
内部数字版本)。现在的判据是 Application 条目是否存在
(旁证是 NACP 能读到,见下;两者任一成立即算"游戏在这台机器上"):不存在 → `TitleMissing`
(首页"没有找到",详情页显示本地化的"没有检测到动森游戏");存在但版本不在 `games[]` 里 →
`VersionNotSupported`(首页"不支持当前安装的动森游戏版本",并在状态行下方给出实际版本与本应用支持的
版本)。

详情页的检测结果按 `GateStatus` 输出界面语言对应的文案,不再直接拼接内部英文 `reason` 或
`[blocked]`。版本不匹配时使用 NACP 显示版本与清单 `displayVersion`,例如"当前动森游戏 2.0.0,
本应用支持 3.0.3";原始数字版本与英文诊断仍写入 `log.txt`,供排查使用。

**"1.0.0 / 3.0.3"这种给人看的版本串来自 NACP。** 选中的游戏在系统菜单里按 `-` 显示的
`Ver. 1.0.0`,就是应用控制数据(control.nacp)里的 DisplayVersion 字段:

```text
nsGetApplicationControlData(NsApplicationControlSource_Storage, 01006F8002326000, buf, 0x24000, &actual)
  buf                        = NsApplicationControlData { NacpStruct nacp; u8 icon[0x20000]; }   (0x24000)
  nacp->display_version      = NACP + 0x3060,16 字节(0x10),以 NUL 结尾的 UTF-8,如 "1.0.0"
```

偏移与大小由 libnx 的 `switch/nacp.h` 决定,用 `offsetof(NacpStruct, display_version)` 与
`sizeof` 复核(`0x3060` / `0x10`;`sizeof(NacpStruct) == 0x4000`),代码里不写死 0x3060。
这条读取**不需要游戏在运行**,相册 applet 模式即可。缓冲区必须自带整个声明窗口(见 4.2 节的同类
规则),并且是页对齐的静态数组:0x24000 = 144 KB 不该放在线程栈上。读不到(游戏不在,或服务拒绝)
时 `game_display_version` 为空,界面的回退顺序是:门控匹配上的那个清单条目的 `displayVersion`
(只有构建被支持时才有)、最后是数字版本号。设计上它拿到的就是系统菜单显示图标/标题名/`Ver.` 用的
那份"当前生效"控制数据(装了更新包的标题,这三项跟着更新走);这一条本次没条件在真机确认(验收时
机器上只有基础版,列在 `docs/device-acceptance.md` 的未覆盖项里),所以日志把它与数字版本并列打印,
方便随时对照。

只装基础版的情形已在真机上验过(2026-10-10,一台没有更新包的机器):`log.txt` 给出
`game version: 1.0.0 (NACP display version, from nsGetApplicationControlData)`,同一份日志里
`meta type=Application(0x80) storage=5 version=0(0)`、`detected build: title=01006F8002326000
version=0 contentId=(unavailable)`、`gate: version-not-supported (title supported but version
2228224 != detected 0)` 三行同时成立。装了更新包的机器还要确认读到的串**与系统菜单 `-` 显示的
`Ver.` 完全一致**(那时 `detected build: version=` 应是更新标题的数字版本,如 2228224);两者若
不一致,以数字版本为准排查:界面显示的是控制台自报的串,数字版本才是门控输入。

**"已安装版本"与"正在运行版本"也是两个问题。** 升级包装好后，`ns`/`ncm` 立即描述新的已安装
build；正在运行的旧进程要到关闭并重新启动游戏后才消失。界面中的版本和兼容性判定必须使用前者；
后者只决定“现在能否安全写文件/新 Agent 何时生效”。详情页的“动森是否运行”和 ModuleId 诊断可以
继续保留，但不能让它们改写门控结果。

同一情形还有一条附带规则:**"没装更新包"不是异常**。1.0.0 机器的 `ncm` 读更新标题会返回
`0x00000E05`(ncm 的 ContentMetaNotFound,2026-10-10 实测),而那时 `ns` 的内容表里本来就没有
Patch 条目 —— 先把"没有更新包"写进 `problems`,详情页就会给一台健康机器挂一行"检测异常"。
现在只有一种情况才算异常:`ns` 的内容表确实列出了 Patch 条目、`ncm` 却仍然读不到更新标题。
那个失败本身不需要丢证据:同一份 `log.txt` 里的 `meta type=…` 列表与
`detected build: … contentId=(unavailable)` 仍然逐行写着实际读到了什么。

Patch 的元数据库位置必须跟 ① 返回的 `storageID` 走,不能固定查 SD。正版系统上购买并安装的
更新可能位于内置用户存储(`storage=4`),而 `ns` 仍能从全局应用信息中读到最新 NACP 和 `3.0.3`;
固定打开 SD(`storage=5`)的 `ncm` 数据库会返回 `0x00000E05`,随后门控拿着未读到的数字版本 `0`
拒绝安装,详情页就会出现"当前 3.0.3、本应用支持 3.0.3"却仍判定不支持。找到 Patch 时使用它的
`storageID`;只有 `ns` 没有给出可用位置时才依次查询内置用户存储与 SD。任何一次查询成功都必须
优先采用该成功结果。`ns` 已确认没有 Patch 时,两次查询都返回 `0x00000E05` 仍属正常;数据库
打开失败、返回其它错误,或 `ns` 本身无法回答而两次查询都失败时,才计入 `problems`。

## 4. SD 写入约定(实现约束)

`fs` 服务**不允许写到 EOF 之外**:对刚创建的空文件直接 `fsFileWrite` 不会扩展文件,写入静默失败
(错误码在返回值里,只看屏幕看不出问题)。所有对 SD 的写入都必须按下面的顺序:

```text
fsFsDeleteFile(路径)                     # 需要重建时
fsFsCreateFile(fs, 路径, 0, 0)           # 或按最终长度创建
fsFsOpenFile(fs, 路径, FsOpenMode_Write, &file)
fsFileSetSize(&file, 目标结束偏移)        # ← 关键步骤,每次写入前把文件撑到目标长度
fsFileWrite(&file, 当前偏移, 数据, 长度, FsWriteOption_Flush)
fsFileFlush(&file) / fsFileGetSize(&file, &size)   # 收尾与自检
```

同样适用于安装引擎写 `subsdk9` / `main.npdm` / `acnh-agent.version`:先写临时文件并 `SetSize`,
校验后再改名落地。参考实现:`src/sphaira/source/fs.cpp` 的 `write_entire_file`(CreateFile →
OpenFile → SetSize → Write)。

### 4.1 路径必须是以 `/` 开头的绝对路径

`fs*` 系列只接受绝对路径。清单里的 `files[].target` 按契约是相对路径(`atmosphere/...`,
`manifest::IsSafeTarget` 明确禁止前导 `/`),**直接把它交给 `fsFsCreateFile` 会被 FS 拒绝**:
真机实测返回 `0x2EEA02`(module=2 FS,description=6005),而且只有 `create` 会失败 —— 读、校验
(干跑)全都正常,表现为"干跑 3/3 通过、真装第一步就失败"。

写盘探针(`/switch/ACNH-Manager/dev-writeprobe`,见第 6.5 节)在同一台机器上给出的矩阵:

| 目标 | 路径写法 | create 结果 |
|---|---|---|
| `/switch/ACNH-Manager/` | 绝对 | `0x00000000`,write/read/delete 全通过 |
| `switch/ACNH-Manager/` | 相对 | `0x002EEA02` |
| `/atmosphere/contents/01006F8002326000/exefs/` | 绝对 | `0x00000000`,write/read/delete 全通过 |
| `atmosphere/contents/01006F8002326000/exefs/` | 相对 | `0x002EEA02` |

结论有两条:①相对路径就是这个错误码的唯一原因;②**applet 模式可以写 SD 卡,包括游戏目录**
(所以不需要为了写盘去要 application 模式)。引擎因此把所有落到 `fs*` 的路径都过一遍
`install::AbsolutePath()`(读、写、哈希、改名、删除、建目录),清单里的相对 target 只在
`state.json` 与清单里保持相对形态。

### 4.2 路径必须放在有富余的缓冲里(否则 `0xD401`)

libnx 的 `fs*` 把路径当作**声明长度为 `FS_MAX_PATH`(0x301)的 IPC 缓冲**传出去 —— 不管字符串
实际多长 —— 而服务端会**按这个声明长度映射一整段页对齐的窗口**。于是:只要路径字符串落在某个
映射末尾的 0x301 字节内,这段窗口就会伸进没有映射的页,内核直接返回 `InvalidMemoryState`
(`0xD401`),而那个目录其实好端端地在那儿。

真机实测(设备端逐调用追踪,见 `docs/device-acceptance.md` 的"路径贴着映射边界"一节):

```text
fsop: mkdir rc=0x0000D401 ptr=0x329C697E80 region=0x329C674000+0x24000
fsop:   window=0x329C697E80..0x329C698181 region_end=0x329C698000 last_page type=0x0(unmapped)
```

窗口比映射末尾多出 0x181 字节,最后那一页是未映射的。同一次会话里,凡是窗口留在自己映射内的
调用(`region_end` 远在窗口之后)**全部成功**,包括同一个目录上的 create/delete/opendir ——
所以它不是卡的问题,也不是"fs 会话失联",而是**这个指针的位置**。哪个分配会落在映射末尾由
分配器决定,因此 `std::string` 拼出来的路径有时好有时坏,重启应用后又换一个位置,表现为"时好
时坏、失败点还会在文件之间漂移"。

**规则:交给 `fs*` 的缓冲必须自己盖住整个声明窗口** —— `[buf, buf + FS_MAX_PATH)` 要落在那块缓冲
自己的字节里。两条做法缺一不可:路径先复制进 `util::FsPath`(`source/util/fs_path.hpp`,长度
`2 × FS_MAX_PATH` 的局部缓冲);缓冲本身就是数组时(局部变量或结构体成员),数组也**必须 ≥
`FS_MAX_PATH`**,并用 `static_assert` 钉住尺寸。引擎、环境探测、主程序、日志与开发开关检查现在都
照此办理;新增对 SD 的访问时同样如此 —— 不要把调用者的指针直接递下去。
2.0.0 的开发期就漏了两次:本机文件来源的 `fsFsOpenFile`(路径是选择器拼出来的 `std::string`)与
"读挂载内容里的一个文件"那条(`"/" + 目录项名字`),真机实测同一循环 47 次打开 5 次 `0xD401`
(约 10%,表现为"偶尔一次,退回去重进又好了"),补上 `util::FsPath` 后同样循环 60 次为 0。

**平台自己就是这么做的**:在带符号的官方 SDK NSO 里核对过
`nn::fs::detail::FileSystemServiceObjectAdapter::DoCreateFile` —— 它把路径拷进自己的一块
`FS_MAX_PATH` 零填充缓冲,长度装不下时返回 fs 的 `TooLongPath`(6003),然后把**这块缓冲**按完整
声明长度发出去;既从不转发调用者的指针,也从不缩小声明长度。也就是说"把声明改成
`strlen(path) + 1`"不是官方形状,本仓库不采用。

libnx 侧那份报告已被上游移到**非公开仓库**(链接对普通账号不可见),本仓库看不到它、也不跟踪它
的状态:上面这条规则是本仓库自己的保险,不依赖上游是否修改。

## 5. M0 环境探测(spike)

M0 的目标是在真机上把上节调用链钉死,并留下可复核日志。行为:

1. 挂载 SD,重建 `/switch/ACNH-Manager/spike.log`(并追加 `spike-history.log`);
2. 打印 HOS 版本、applet 类型与目标 title id;
3. `nsListApplicationContentMetaStatus(01006F8002326000)` 列出每条 content meta 的类型/存储/版本;
4. 只读列出 `atmosphere/contents/01006F8002326000/exefs/` 现有覆盖文件与大小;
5. 若游戏进程存在,用 `dmnt:cht`(65003 + 65002)读 `main` 的 ModuleId,判断内存中的进程是否仍是
   旧 build;它是运行态提示,不是已安装 build 的门控输入;
6. 服务可获取性表(`fsp-ldr`/`fsp-srv`/`lr`/`ncm`/`pl:u`/`dmnt:cht`/`spl:` 的 open 与 domain 转换);
7. `fsp-ldr` 四步拆解(smGetService → ConvertToDomain → SetCurrentProcess → OpenCodeFileSystem);
8. 备选取 FS 路径:`lr` 解析程序路径、`fsOpenFileSystemWithPatch/WithId`(type 0/1/8)、
   `fsOpenDataFileSystemByProgramId`;
9. `ncm` 列出目标标题的 content meta 与内容 id(与 `lr` 路径里的 id 交叉复核)。

spike 只读:不写游戏目录,不创建 `state.json`。

### 实测记录

| 项 | 结果 |
|---|---|
| 运行日期 / 环境 | 2026-09-16~17,HOS 22.1.0,HOS raw `0x00160100` |
| 首次运行日志为空 | 已定位并修复:写文件前必须 `fsFileSetSize`(见第 4 节);修复后每次运行都完整落盘 |
| `nsListApplicationContentMetaStatus` | Application(storage=5,version=0)、Patch(storage=5,**version=2228224**)、3 个 AddOnContent |
| `dmnt:cht`(游戏运行中) | `program_id=01006F8002326000`,`module_id=FF1D1C05670DB6021C85B624A710B963` —— 与预期一致 |
| `fsp-ldr` | 不可用:相册 applet 模式与应用模式(R 键 title override)下 `smGetService("fsp-ldr")` 均返回 `0x615`,与游戏是否运行无关;四步拆解确认失败在第 1 步 |
| 其他服务 | `fsp-srv`/`lr`/`ncm`/`pl:u`/`dmnt:cht`/`spl:` 均可打开(`fsp-srv` 还能 domain 转换,故排除"服务访问被整体拒绝") |
| `fsOpenFileSystemWithPatch/WithId`(type 0/1/8) | 全部被拒(`0xfdeee202` 等);`fsOpenDataFileSystemByProgramId` 同样被拒 |
| `lr` 程序路径 | 可用:`@SdCardContent://registered/00000010/80cbc793d37b6f493ba53561106bb5c6.nca`(这个 id 是基础标题的 Program 内容,不能当门控,见下一行) |
| 现有 exefs 覆盖 | `subsdk9` 105 837 B、`main.npdm` 1 652 B、`acnh-agent.version` 219 B |
| 冷启动未进游戏 | 重启整机、不进游戏直接运行 spike(applet 模式,`application running=0`):`ns` 版本、`ncm` 数据库与内容列表**全部可用**;`ncm[update]` 给出 version 2228224(type=0x81)与 type=1 内容 id `E10617820DB06889E1638499478DA0DE` ✔ |
| `lr` 与 `ncm` 的关系 | `lr` 解析 base title id 返回 `@SdCardContent://registered/00000010/80cbc793d37b6f493ba53561106bb5c6.nca`,而 `ncm` 显示 `80CBC793…` 属于**基础标题**(version 0)的 Program 内容;因此门控改用 `ncm` 的更新内容 id |
| 指纹绑定(游戏运行中,同一次运行) | `dmnt:cht` 的 ModuleId `FF1D1C05670DB6021C85B624A710B963` 与 `ncm[update]` 的 version 2228224 / type=1 内容 id `E10617820DB06889E1638499478DA0DE` 同时成立;`tools/summarize-spike-log.py` 判定安装门控 ①+② PASS，并单独报告运行进程 ③ 的 ModuleId 匹配情况 |

## 6. 核心逻辑模块

判据与决策已从探针代码抽成**不依赖 libnx 的纯逻辑**,主机侧可直接测试;真机部分只负责"取数"和"落盘"。

| 模块 | 职责 |
|---|---|
| `source/util/json.*` | 极简 JSON 子集解析与输出(对象/数组/字符串含 `\uXXXX` 与代理对/数字/布尔/null),对象保持插入顺序。**通用基础设施**:清单、安装记录、设置文件三处都用它,所以放在 `util/` 而不是清单模块里 |
| `source/manifest/manifest.*` | 发布清单解析与**安装边界校验**:schema、`target` 路径安全与长度上限（加上安装器补的前导 `/` 后不能超过 FS_MAX_PATH）、`sha256` 64 位十六进制、`size>0`、`restart` 取值、`app.minVersion`;Agent 版本、dirty、build flags 仅作为可选展示信息,不构成安装兼容门槛 |
| `source/install/gate.*` | 门控判定 `Evaluate()`、安装决策 `Plan()`、`state.json` 的序列化/解析 |
| `source/env/config_ini.*` | `override_config.ini` 与 per-title `config.ini` 的语义解析,产出"启动游戏要不要按键"的人话提示(纯逻辑) |
| `source/env/cheat_file.*` | 旧金手指冲突的**两半判据**:文件名(`IsLegacyCheatFileName`:主模块号前 8 字节的十六进制 + `.txt`,20 字符,大小写都认)与内容(`ChatCodeCheatEntry`:文件里存在同时读 `main+0x05255A60`(文字输入对象)和 `main+0x5474040`(玩家链)的条目)。文件名形状来自 dmnt 的载入路径,内容判据来自 cheat 本身的关键地址:重命名条目不影响识别,而只带玩家链的条目(里程数那条)不会被误报。解析容忍注释、花括号、CRLF 与开头的 UTF-8 BOM(记事本默认就写 BOM,而 BOM 会让第一行不再被当成条目头、连带丢掉那条代码)。纯逻辑,主机侧有回归用例。**这两个地址是版本绑定的**:重生成 cheat(换游戏版本、改偏移)必须同步改常量与夹具,否则检测会静默不再命中 |
| `source/env/detect.*` | 真机取数(只读):`ns` 内容表(含"游戏在不在这台机器上")、`ns` NACP 的 DisplayVersion(给人看的版本串)、`ncm` 更新标题 Program 内容 id、`dmnt:cht` ModuleId、覆盖配置、exefs 现状与旧金手指检测 → `EnvironmentReport` |

### 6.1 覆盖键提示的精确语义(实测澄清)

`override_config.ini` 里有两套键,含义不同:

- `[default_config] override_key`(本机为 `!L`)= **exefs 覆盖**(cheats / `subsdk9`)是否生效的开关:
  `!L` 表示默认生效、按住 L 关闭。这是"覆盖键提示"那一行真正描述的东西。
- `[hbl_config] override_any_app_key`(默认 `R`)+ `override_any_app`(默认 `true`)= 按住该键
  **启动应用**时改为进入 hbmenu。

第二条常被误读成"任何程序"。Atmosphere 的判据是
`override_any_app && ncm::IsApplicationId(program_id)`(`cfg_override.board.nintendo_nx.inc`),
而"应用"的定义是 **`0x0100000000010000` ~ `0x01FFFFFFFFFFFFFF`**(`ncm_content_meta_id.hpp`):

| 启动对象 | id | 分类 | 按住 R 的结果 |
|---|---|---|---|
| 游戏(如 ACNH `01006F8002326000`) | 应用段内 | Application | 进入 hbmenu(以应用身份运行) |
| Nintendo eShop | `010000000000100B` | SystemApplet(`...1000`–`...1FFF`) | **无效果** |
| 游戏新闻 / 设置 / 相册 | 同段 | SystemApplet | **无效果** |

所以界面文案写"启动**游戏**会进入 hbmenu"是准确的(玩家会在意的就是游戏),系统程序不在其列;
本机实测与源码判据一致。

### 6.2 门控状态(`Evaluate`)

| 状态 | 触发条件 | 处理 |
|---|---|---|
| `Supported` | 命中 `games[]` 条目:title 与 version 相同、内容 id 相同 | 允许安装;若运行中的 ModuleId 不同,另给“关闭游戏”提示 |
| `NoManifest` | App 没有可用清单(只可能出现在未导入发布记录的自制开发构建) | 不写盘;首页文案见本表下面那段说明 |
| `TitleMissing` | 控制台上既没有该 title 的 Application 条目,也读不到它的 NACP(游戏真的不在这台机器上) | 首页"没有找到" |
| `TitleNotSupported` | 清单里没有该 title | 拒绝 |
| `VersionNotSupported` | title 有但版本不同(含"只装了基础版、version 0"的情形) | 拒绝;首页给出实际版本与本应用支持的版本 |
| `ContentIdMissing` | `ncm` 读不到内容 id(权限或异常) | 拒绝(fail-closed,不做"降级为仅版本匹配") |
| `ContentIdMismatch` | 版本相同但内容指纹不同(重打包/未支持的新构建) | 拒绝 |

`dmnt:cht` 的 ModuleId 与 `buildId` 不同不再产生拒绝状态。它只设置
`GateResult::running_build_mismatch`；首页安装按钮仍可用，副标题与确认页提示先关闭游戏，实际写入
前再查询一次进程。

**已知且接受的措辞缺口(`NoManifest`)**:首页的状态分类只看"支持 / 不支持"这一个布尔量,没有
"应用自己没有可安装内容"这一态,所以游戏在的时候 `NoManifest` 会借用"不支持当前安装的动森游戏版本"
这个标题 —— 详情页本地化显示“没有可用的安装信息”,英文 reason `no manifest available` 只写日志。正式发布件碰不到它:清单随
NRO 编进去,发布链的自检(`tools/verify-release.py`)会挡住清单缺失或不一致的产物;只有自己从源码
构建、且没有导入发布记录的开发件才会看到。要真正修好得新增第九种首页状态(改 `ui/home_state.hpp`
的分类与优先级、主机用例、以及本文件与 `AGENTS.md` 里"首页八态"的契约),另写一条不含"清单"这类
内部词的玩家文案,再决定那一态的主按钮给什么,所以 2026-10-10 明确决定**不修**,记录在此以免后人
重新判断一次。

### 6.3 安装动作(`Plan`)

按顺序判定:门控未通过 → `Blocked`;无安装记录 → `Install`;记录的内容 id 不同 → `Install`(换构建);
记录的 agent 版本不同 → `Install`(升级/降级);任一文件缺失或 sha256/size 不符 → `Repair`;
全部一致 → `UpToDate`(跳过写入)。

`Plan()` 只比较**记录与清单**,不看卡 —— 这是它保持纯逻辑、可主机测试的前提。**卡上到底有没有
那些文件,由 `install::VerifyInstalledFiles()` 在每次 `Collect()` 之后核对**(记录里每个文件都要
在、且 sha256 一致),不一致就把动作降级成 `Repair` 并把原因写进日志。少了这一步,玩家在应用
之外删掉/改名 `exefs` 之后,首页会一直说"已安装"(真机上被这么报过;验收记录在
`docs/device-acceptance.md`)。

### 6.4 state.json

```json
{"schema":1,"agentVersion":"<current agent version>","agentCommit":"<current agent commit>",
 "contentId":"<supported game content id>",
 "buildId":"<supported game build id>",
 "installedAt":"<UTC timestamp>",
 "files":[{"target":"atmosphere/contents/01006F8002326000/exefs/subsdk9",
           "size":<payload size>,"sha256":"<payload sha256>"}, …]}
```

写入必须遵守第 4 节的 `SetSize` 约定;这份记录也是"卡上应该有什么"的清单,每次 `Collect()` 会
拿它核对卡(见 6.3),核对不上就按 `Repair` 处理。

### 6.5 测试与阶段说明

- 主机测试:`make -C tests`(覆盖 JSON 解析/拒绝、清单校验、路径安全、版本比较、门控状态、
  安装四种动作、state 与 settings 往返、首页八态分类、触摸判定、页眉命中矩形、覆盖键语义多种情形)。
  门控用例包含只装 1.0.0 基础版时必须判成"版本不支持"而不是"找不到游戏"，以及升级包已安装到
  3.0.3、旧进程仍在运行时必须判成 `Supported` 并把 ModuleId 差异降为关闭游戏提示。
- 清单与内嵌 payload 由导入工具从 acnh-agent 的发布产物生成(门控与落盘清单见
  `docs/release-process.md` 第 2 节)。**没导入时**状态页显示"未内置(等待发布导入)",App 仍能
  启动并显示环境,只是无法安装。
下面的探针与开关**只存在于开发构建里**:`Makefile` 的 `DEV_AIDS` 默认 0,`tools/build.sh`(开发循环)
默认打开(构建戳带 `+devaids`),`tools/release.sh` 用 `--release` 关闭并在发布前核对 NRO 里没有探针
字符串 —— 发布件即使看到这些开关文件也不会有任何反应。

- **M0 探针仍随 App 保留**:在 SD 卡上创建空文件 `/switch/ACNH-Manager/dev-probe` 时,App 会在
  环境报告之后额外运行 M0 取证的探针(写 `spike.log`),用于复核 `fsp-ldr` 等已否路线。
- **写盘探针**:存在 `/switch/ACNH-Manager/dev-writeprobe` 时,启动阶段会对"绝对/相对 × 普通目录/
  游戏目录"四种组合各跑一遍 create→SetSize→write→flush→read→delete,把每步返回码写进 `log.txt`
  (见第 4.1 节)。它只创建并删除自己的临时文件,不碰已有文件;定位完写盘问题后应把开关删掉。
- **分段暂停**:存在 `/switch/ACNH-Manager/dev-pause` 时,首帧之前等一次 `+`,之后每画完一段
  (填充/页眉/正文/页脚)再等一次 —— 用来逐段定位渲染崩溃。开关删掉即恢复成"启动直接出界面"。
- **文本界面**:存在 `/switch/ACNH-Manager/ui-text` 时,不走图形界面,退回控制台文本界面
  (`source/ui/text_ui.cpp`)。图形路径排查时的兜底入口。
- **触摸探针**:存在 `/switch/ACNH-Manager/dev-touchprobe` 时,首帧画完后激活触摸屏并在
  `log.txt` 里记录每次按下/移动/抬起的坐标(实测结论见 `docs/device-acceptance.md`),
  用来确认 applet 模式的触摸可用性与坐标空间。定位完应把开关删掉。
- **fs 会话探针**:存在 `/switch/ACNH-Manager/dev-fsprobe` 时,启动阶段与**每次安装/卸载失败
  之后**各跑一遍 `probe::RunFsSessionProbe()`,并在安装/卸载过程中把引擎的每一次 `fs*` 调用
  (`install::SetFsTraceSink`)连同路径指针、所在映射区间、窗口末尾是否越界写进 `log.txt`。
  第 4.2 节的根因就是靠它定出来的;排查"安装失败 / 怀疑卡或会话有问题"时打开,平时删掉。
- **大文件探针**:存在 `/switch/ACNH-Manager/dev-largefileprobe` 时,启动阶段跑一遍
  `probe::RunLargeFileProbe()`:它对这台主机的 `fs` 问"能不能放 > 4 GiB 的普通文件",两半分开测
  ——(A)`fsFileSetSize(4.5 GB)`、(B)不设大小、只靠顺序写长到 4.5 GB;然后把结果与"某个已存在的
  路径能不能当目录打开"写进 `log.txt`。它会写一个 4.5 GB 的文件并在返回前删掉(实测:两块都被拒,
  (B) 恰好停在 4 GiB);只在需要复核卡/文件系统上限时打开。
  **实测结论**(普通文件两块都被拒:(B) 恰好停在 4 GiB;`fsFileSetSize(4.5 GB)` 被拒),以及平台
  真正的"大文件"机制是**拼接文件**:`fsFsCreateFile(path, 0, FsCreateOption_BigFile)` 建出来的东西
  `fs` 呈现成一个文件,`fsFileSetSize(4.5 GB)` 在这种文件上**成功**;探针另测 C1,对卡上已有的
  4.65 GB 包直接打开它的分片(`…nsp/00`、`…nsp/01`,分别 4,294,901,760 与 355,338,011 字节,
  和 = 4,650,239,771 = `fs` 报的单文件大小),以此判定某个具体文件是不是拼接文件 —— 注意
  "能不能当目录打开"**不能**用作判据(`fs` 对拼接文件和普通文件都拒绝)。本机文件来源能直接装
  这种包,安装路径读到的就是一个普通文件。

## 7. 界面层

| 模块 | 职责 |
|---|---|
| `source/ui/gfx.*` | framebuffer 上的最小绘制层:填充、矩形、描边、带 alpha 的像素混合 |
| `source/ui/font.*` | FreeType + 主机共享字体(`plGetSharedFontByType`,Standard/简中/扩展简中/繁中/韩文),带按字号分组的字形缓存;缺字自动换下一款字体 |
| `source/ui/app.*` | 页面状态机(首页 / 详情 / 安装确认 / 卸载确认 / **进度** / **功能说明** / 结果 / **游戏安装器** / **启动自检**)、输入处理、卡片式布局与渲染;首页状态由 `ui/home_state.hpp` 的八态分类决定 |
| `source/ui/settings.*` | 用户设置(`settings.json`:界面语言与 `installTarget`)的解析与序列化(纯逻辑,主机可测) |
| `source/ui/footer_version.hpp` | 页脚构建标识:干净发布显示本地化版本号,开发/脏/手工构建保留完整构建串 |
| `source/i18n/strings.*` | 简中 / English 双语文案表(`StringId` 枚举 + 两列),由主机测试保证两边都补齐 |
| `source/util/text_wrap.hpp` | 折行规则(纯函数,主机可测):拉丁文本按空格断词、超长单词才中段断、CJK 按字断、`\n` 强制换行 |

- 链接依赖:`-lfreetype -lharfbuzz -lpng -lbz2 -ljpeg -lcurl -lzstd -lmbedtls
  -lmbedx509 -lmbedcrypto -lsodium -lz -lnx`。portlibs 里的静态 FreeType 自带 harfbuzz
  auto-hinter、PNG 与 bzip2 支持;libsodium 只用于 Ed25519 验签。FreeType 头文件在
  `$(PORTLIBS)/include/freetype2`。
- 渲染循环:`framebufferCreate` + `framebufferMakeLinear`,每帧 `framebufferBegin/End`。
  **绘制高度只能取 `win->height`,不能取 `height_aligned`**:线性影子缓冲是按窗口高度分配的
  (`stride * ((win->height + 7) & ~7)`),`height_aligned` 却是 GOB 向上取整(720 → 768 行);
  按它绘制每帧会越界写堆 48 行(约 245 KB),破坏与 hbl 加载器共享的进程堆,表现为
  "进入游戏或按键就整机崩溃"。宽度用 `width_aligned` 是安全的(1280 本来就对齐)。
- 交互(现状):首页始终有一个焦点按钮。首页按三层按钮布局导航：`上` / `下` 只在层之间移动，
  `左` / `右` 只在同一行的按钮之间移动，到边缘不环绕；左摇杆按主轴方向执行同一映射，
  `A` 执行当前按钮
  (安装 / 重装 / 重试 / 检查更新 / 卸载 / 安装或删除桌面快捷方式);首页不再用 `X` / `Y` / `ZR`
  快捷键。**`L` / `R` 在"给人看"的页面之间循环**(状态 → 详情 → 功能说明,两头环绕;顺序与
  页眉绘制顺序一致,规则在 `ui/header_tabs.hpp` 的 `CyclePeerTab`,由主机测试钉住),以后新增
  同类页面不需要新键;详情页 `A` 切换界面语言、`Y` 打开运行日志、`ZL` 开关"允许开发清单";
  `B` 返回、在状态页再按一次退出;**`+` 是模式键**(游戏安装/更新,排他,`B` 才能出,不进环),
  `-` 可从常规页面直达功能说明(运行日志页例外,那里的 `-` 清空当前日志),`B` 回到进来时的那一页。页眉从左到右读作
  `＋ 游戏安装/更新 / Ⓛ 状态 / 详情 / 功能说明 Ⓡ` —— 不受 `L`/`R` 控制的那个入口单独排在最前,
  受控制的三个页面挨在一起,`Ⓛ` / `Ⓡ` 贴在这组的两端(打开它的键在左、关闭它的键在右);
  页脚另有 `L / R 切换页面` 的纯文字提示(只写在页眉还显示标签页的页面);徽标写的是**这个键会做什么**:环的两端戴
  `Ⓛ`/`Ⓡ`,环中间的页面不戴(没有键直达它),`＋` 戴自己的键;触摸仍然直达(点哪一格去哪一页,
  不经过环)。**安装页要把 `L`/`R`/`＋`/`－` 全部吞掉**:它隐藏了页眉标签页,而这些键都挂着页眉
  入口,不吞就会在玩家手里还拿着包(占位、已打开的卡上文件)时把他带走,并绕过
  `LeaveGameInstall()` 的清理。顺序本身也是契约 —— 真机测试靠“哪个入口带下划线”判断当前
  在哪一页,而判定用的是**页面自身特征**(首页内容与当前焦点、说明页左下那块二维码),不依赖
  入口的位置,所以改名或换语言都不会让它误判。
  安装/确认/进度/功能说明/结果/卸载各自一页,共用同一套渲染;说明页里的二维码由 `tools/make-qr.py` 从
  《森友物码册》小程序码采样成模块矩阵(`data/qr_miniapp.bin`),界面用矩形填充逐格画出,主机侧没有图片解码器。
- **输入统一走动作表**(`source/ui/action.hpp`,纯逻辑 + 主机测试):一个控件 = `{id, 矩形,
  是否可用}`。触摸用 `HitTest` 命中它;普通页面用 `MoveFocus` 做空间移动,首页使用独立的
  `MoveHomeFocus` 把方向键与左摇杆归一成上下左右，并按按钮的 `y` 坐标建立严格的相邻行：
  上/下只在相邻层之间、左/右只在行内移动，不跨层且不环绕。`A` 执行当前焦点。触摸本身在
  `source/ui/touch.*`:
  主按钮因联网检查从禁用变为可用时，若焦点正停在「检查更新」，会同步移到主按钮；焦点在其他
  已选按钮上时不会被后台检查抢走。
  只初始化一次,之后每帧读 `hidGetTouchScreenStates`,坐标即屏幕坐标(实测见
  `docs/device-acceptance.md`);没有触摸(座机模式/服务不可用)时按钮依旧可用。
- **点击判定在 `TapTracker`**(同文件):触摸面板**只在手指接触时给出坐标**,松手那一帧
  `state.count == 0`、没有位置可言,所以"按下期间的最后坐标 + 最大偏移"必须由自己记住 ——
  拿松手帧的坐标去做拖拽判定,会让每次点击都被当成拖出屏幕的滑动而静默丢弃(真机踩过,
  `docs/device-acceptance.md` 有复现数据)。规则:全程偏移 ≤ 32 px、且抬手点仍在同一个启用
  动作上才触发;滑动(偏移超限)一律不触发。
- **画出来的按钮必须能点**。页眉的 `L 状态` / `R 详情` 与页脚的 `Ⓑ` 提示都是按钮:它们和
  对应按键走同一条 `ActivateAction` 路径,命中矩形与绘制几何共用同一个布局函数
   (`ui/header_tabs.hpp` 的 `LayoutHeaderTabs`,页脚的 `LayoutFooterHint`,安装页页眉那两组存储
   控件组用 `ui/storage_bars.hpp` 的 `LayoutStorageBars` —— 整组就是命中区,圆标、文字、长条与留白
   都在里面),避免"画得到、点不到"再次发生(真机收到过这个反馈)。这些外壳控件在每页自己的控件
   **之后**追加,进入页面
  仍落在主按钮上;只读页(详情)开头清空动作表,点空白处不会误触上一页的按钮。
  **唯一的例外是进度页**:安装/卸载期间引擎占着这条线程,页面上不放任何控件,也不处理按键,
  于是它连页眉标签与页脚提示都不画(画了就是"画得到、点不到"的反面教材)。
- **漏看就会出错的消息留在首页**。首页状态行只讲安装状态,但有一类事实不是状态、却会改变结果:
  游戏目录里还留着会冲突的金手指(见 §6 的 `env/cheat_file.*`:文件是
  `cheats/<主模块号前 8 字节>.txt`,且其中确有一条读文字输入对象的条目)。它和 agent 走同一条
  游戏内输入通路,两个一起用会重复生成物品。这类消息画成卡片区上方的琥珀色警告条,同时仍在详情页
  保留一行 —— 分层规则见 `AGENTS.md` 的文案原则。
- **警告条给绝对路径,不给文件名**。`/atmosphere/contents/01006F8002326000/cheats/…txt` 是玩家
  能自己去找的东西;只给文件名,屏幕上没有任何地方说明它在哪里。路径比名字长 42 个字符,所以这一行
  用 `kFontSmall`(18),而 `kHomeWarnHeight` 与按钮位移 `kHomeWarnShift` 都由行高推导,改字号
  不会让警告条压到按钮。
- **警告条说的是代码,不是文件**。文案是"检测到可能冲突的旧金手指代码" —— 文件躺在卡上没问题
  (§6 的 `env/cheat_file.*` 只在文件里真有那条读文字输入对象的代码时才报),所以要说的对象是代码,
  路径只回答"东西在哪"。颜色是琥珀橙:边框与三角用 `kWarnBright`(装饰,可以亮),文字用 `kWarn`
  (要能在浅色底上读),底色 `kWarnTint` 是淡黄而不是偏红的浅桃色 —— 警告不是错误,红只留给失败。
  这一行**不加**按钮用的 `kLabelOpticalBias`:那个偏置是给 110 px 按钮里的标签校的,用在这里会把
  文字压到三角下方(真机实测前后各量一次,数字见 `docs/device-acceptance.md` 的同名一节:
  加偏置时文字墨迹中心比三角低 4.5 px,去掉后高 1.5 px)。
  读不出内容的金手指文件(超过读取上限或打不开)仍然报警,只是没有条目名 —— 宁可多报一次,
  也不要漏报一个真在冲突的文件。
- **警告条的位移写在 `BuildHomeActions` 里**,不是渲染里:触控目标就是从那边的动作表来的,
  只在渲染里移动会让手指按到旧位置。

### 7.1 绘制与排版约定

页脚右侧只承担“这是哪一份程序”的身份说明。构建串同时含 `+release`、且不含 `+devaids` 或
`-dirty` 时才视为正式发布,显示 i18n 文案 `版本 %s` / `version %s`;其他构建继续显示完整构建戳。
浏览器镜像页在发布版显示同一个版本号;开发版为窄屏只显示紧凑的 `src` 串,点按复制完整值。
自动刷新比较仍使用完整构建戳,显示值与构建身份由不同页面标记注入,不能混用。`log.txt` 首行
始终保留完整构建戳。

- **键徽章里的字母走合成加粗**(`Font::DrawBold`):主机共享字体只有一档字重,18px 的字母在 40px
  圆里显得单薄,于是同一个字形多画一遍(右下各偏 1px、连带对角线共 4 遍)。真机实测白字墨迹
  `Ⓧ` +13%、`Ⓨ` +8%;页眉三个入口(功能说明 / 状态 / 详情)与页脚 `Ⓑ` 用同一函数,风格统一。

界面出过的两类事故都来自"约定没写下来",所以这里定死:

- **两套 Surface,坐标约定不同,名字即约定**。`Clipped(x, y, w, h)` 只收缩绘制范围,
  坐标系仍是绝对像素(用来给整页兜底,例如"不许画到页脚上");`Subview(x, y, w, h)`
  把原点挪到该矩形左上角,子视图内用**局部**坐标(用来把一段内容锁进卡片/列表)。
  两者都与上一层裁剪自动求交,所以页级限制会传递下去。混用两者会让整块内容被静默裁掉
  (卡片框还在、正文全空),因此卡片正文、文件列表一律用 `Subview`。
- **折行只有一份实现**。`ui/font.*` 的 `Wrap` 是唯一折行逻辑,`Draw`、`Measure`、
  `LineCount`、`Fit` 都从它派生,保证"量出来的行数"与"画出来的行数"一致。
  布局按量出来的行数算行高和卡片高度,而不是写死行距 —— 长值折行后压到下一行、
  或正文越过卡片下边框,根因都是这两者不一致。
- **断词规则在 `util/text_wrap.hpp`**:拉丁文本在空格处断(放不下的词整体下移),
  只有单个超长单词才允许中段断;CJK 没有空格,保持按字断。这条规则单独抽成纯函数是因为
  它无法靠眼睛验收 —— 真机出现过英文句子被劈成 `Note: hol` / `ding R` 的情况,
  现在有主机测试逐条钉住(含这个具体用例)。
- **长文本按行截断,完整内容进日志**。`Fit(text, size, width, max_lines)` 超出时在末行
  补省略号;清单校验原文这类开发者向信息用小一号字(`Row::size`),界面只画得下的部分,
  完整文本写进 `log.txt`。
- **界面语言是进程级的**。`i18n::SetLanguage()` 跟着界面切换走,安装引擎、网络层等
  非 UI 模块用 `i18n::Text` / `i18n::Format` 取文案;凡是**采集时就拼好的句子**
  (如覆盖键建议)必须在切语言后重新采集一次,否则会留着旧语言的文本(实测过)。
- **页面装不下时按固定顺序让步**。详情页的收紧阶梯是一张表(`RenderDetails` 的 `LayoutTier`):
  行距 `kRowGap` → 行距 0 → 底部留白 16 → **整页降一档字号**(`kFontSmall`)。加最后这一档
  是因为英文详情页在"覆盖键提示"折成两行、又多了聊天码那几行之后,连 16 px 底部留白都不够:
  宁可整页小一号,也不让最下面那张卡片被裁掉(裁掉的正是给用户看的最后一行)。三张卡片的行间距
  同样在 `kRowGap`(默认 8)与 0 之间自动下调;
  卡片高度由内容算出,最后一张补满剩余空间但绝不越过页脚。日志会打印每次布局的实际值
  (`status: layout row_gap=… needed=… available=…`),判断"排版是不是被压紧了"看这一行。

## 8. 安装 / 卸载引擎(M2)

| 模块 | 职责 |
|---|---|
| `source/util/sha256.*` | 自带 SHA-256(纯 C++17),标准测试向量校验,支持分块流式更新 |
| `source/util/time.*` | Unix 秒 → `YYYY-MM-DDTHH:MM:SSZ`(纯函数) |
| `source/install/engine.*` | 落盘与记录:目录递归创建、整文件读写、分块哈希、`WriteFileVerified`(临时文件 → `SetSize` → 写入 → 回读校验 → 备份改名 → 删备份)、`state.json` 读写、`Install()`/`Uninstall()` |

### 8.1 写入与替换顺序(不写半截文件)

```text
阶段一(不碰已装文件):payload 读取 → 大小比对 → sha256 比对
  → 每个目标各写一份 .acnh-tmp:CreateFile → SetSize → Write(Flush) → 回读 sha256
阶段二(只剩改名):目标已存在则先改名 .acnh-old → .acnh-tmp 改名到目标
  → 三个文件都落位后写 state.json(同样先写 .acnh-tmp 再改名)
  → 全部成功后才删除所有 .acnh-old
```

阶段一失败:还没有碰过已装文件,只清掉自己写的临时文件即可,**卡片逐字节不变**。
阶段二失败:已经落位的文件用 `RestoreBackup()` 逐个恢复(`.acnh-old` 换回目标),
`state.json` 写不进去时同样回滚三个游戏文件 —— 记录与文件永远成对,不会出现"文件是新的、
记录还是旧的"这种状态。恢复用"先删目标再改名"而不是直接改名:rename 落在已存在路径上会失败
(见 §2.1),那样会把备份留在游戏目录里。任一步失败都立即返回错误,下次运行由 `Plan()` 判定为
`Repair`。

安装与卸载的结果(成功与否、写入/删除几个文件、失败原因)都会写进 `log.txt`:
`install: ok=… files=… error=…` / `uninstall: …`。失败原因过去只出现在结果页上,用户报障时
无法从日志回看 —— 故障注入测试期间正好撞上过一次,所以现在两条路径都留痕。

启动时那一段诊断块同样如此:`gate:` / `manifest:` 两行必须**按这个构建实际携带的清单**来写
(`ReportEnvironment` 解析内嵌发布物再 `Evaluate`)。这两行曾经在发布导入出现之前被写死成
"no embedded release manifest",于是每个真实构建的日志都说 `no-manifest`,而同一个构建的界面上写的是
`supported` —— 报障时读到的是日志,所以宁可多花几行代码解析,也不要让日志与界面各说一套。

**曾经看起来像"会话失联"的那个失效模式**已经定位并修掉:某些序列之后同一会话里成片失败、错误码
恒为 `0xD401`,真因是**路径字符串贴着映射末尾**导致 IPC 窗口越界(第 4.2 节),现在所有路径都走
`util::FsPath`。`install::IsStaleSessionError` 与结果页那句"退出本程序后重新打开,再试一次"
(`i18n::StringId::ResultRelinkHint`)作为兜底保留:真出现这个签名时,重启应用是实测有效的动作。
复现步骤、逐调用追踪数据与修复验证见 `docs/device-acceptance.md` 的"路径贴着映射边界"一节。

### 8.2 卸载

按 `state.json` 里的路径**逐条删除,不校验 sha256**:玩家手工改过的文件(比如自己换了 agent)
也必须能删掉,拒删比误删更伤用户。每个条目都会尝试——删到一半停下会留下"既不完整也删不掉"的
目录——删不掉的汇总成一条原因返回。全部删成功后,`exefs` 目录只在为空时删除(非空说明还有别人的
文件),最后删掉 `state.json`。

### 8.3 清单来源与"开发用清单"

- **正式通道(内嵌)**:`tools/import-agent-release.py` 通过门控后把清单与 payload 写入 `data/`,
  构建时由 devkitPro 的 bin2s 变成 NRO 里的 `.rodata` 符号(`source/payload/embedded.*` 读它们)。
  所以正式安装完全离线,且不需要 romfs、devoptab 或任何服务 —— 这条路径在本机上被反复验证是安全的。
- **开发通道(SD)**:`/switch/ACNH-Manager/dev-manifest.json` 与 `/switch/ACNH-Manager/payload/`
  由 `tools/make-dev-manifest.py` 从 acnh-agent 的构建产物生成;只在正式通道不可用、且详情页
  显式**允许**(详情页按 `ZL` 开关"允许开发清单")时才读;开发通道与开发 payload 必须成对出现。
  它是我们自己的调试入口,
  不是用户路径:**发布包、商店包与用户卡上都不应包含这两个对象**,开发卡上的这份
  必须与当前发布版一致(把 `packaging/agent/<版本>/` 的三个产物与 `manifest.json` 推到
  `payload/` 与 `dev-manifest.json`),否则一旦内嵌通道缺失,回退安装的是过期 payload。
  允许开发清单时才会被读到。App 用两处文案区分来源("已内置(NRO 自带)" / "开发用清单文件")。
- 网络清单必须先通过 P-256/Ed25519 签名;通过后 Agent 的版本、协议、dirty 和 build flags
  不作为安装门槛。未来已签名的 Agent 不需要为了元数据变化同步升级 Manager。
  开发清单没有网络发布签名,因此仍必须由详情页显式打开"允许开发清单",UI 会标注来源。
  这个开关**不持久化**(每次启动回到默认的"拒绝开发清单"):它是调试入口,不该跟着用户走。
- payload 与清单同源:内嵌清单配内嵌 payload,开发清单配 SD 上的 payload 目录,不会混用。
- **开发构建的更新检查 URL**:`ACNH_DEV_AIDS=1` 的构建若看到
  `/switch/ACNH-Manager/dev-update-url`,会用其中第一行 HTTPS 地址替代默认
  `agent-manifest.json` 地址;空文件、非 HTTPS 内容或 release 构建都会忽略它并回退默认地址。
  这只是本地联调入口,签名清单、`manager` 对象、大小/哈希与 NRO 身份检查都不放宽。
- `干跑模式`只做校验与统计,不写任何文件;图形界面**不提供**这个开关(用户只关心安装与卸载),
  它留在开发用的文本界面(`ui-text`,默认开启,按 `Y` 切换;那个界面里开发清单开关是 `ZL`)。
  两边的确认页都会列出将要写入的文件与大小。

## 9. 联网检查更新与一键更新

一次检查要做三件事:把清单取回来、证明它是我们发的、必要时把它当升级来源用。每一段各管一件事:

| 模块 | 职责 |
|---|---|
| `source/net/http.*` | 本仓库唯一的 HTTPS 传输(libcurl + mbedTLS,套在 libnx 的 BSD socket 服务上)。只接受 `https://`;连接 5s、总 8s 超时;正文有上限(清单 512 KiB、payload 4 MiB);失败以**数据**返回(outcome + 原文诊断),从不抛异常或终止进程;**TLS 证书校验关闭**(原因见 9.1) |
| `source/net/ed25519.*` | libsodium 验签 Ed25519;公钥来自编进 NRO 的 `data/agent_ed25519_pubkey.bin`,签名输入带固定领域前缀 |
| `source/net/signature.*` | 迁移窗口内的旧签名验签:mbedTLS 校验 ECDSA P-256 `.sig`,公钥来自 `data/agent_pubkey.bin` |
| `source/net/update.*` | 拉清单 → 优先拉 `.ed25519.sig`,失败时回退 `.sig` → 验签 → 解析;返回 `UpdateOutcome` + 原文诊断(玩家侧措辞由界面按当前语言渲染) |
| `source/net/update_task.*` | 工作线程(128 KiB 静态栈):检查在独立线程上跑,界面每帧 `Take()` 一次结果 |
| `source/install/network_source.*` | 按 `baseUrl + files[].source` 下载 payload;落盘的信任来自引擎自己的校验(每个文件先对清单里的 size + sha256) |

HTTP 失败诊断通过 `CURLOPT_ERRORBUFFER` 保留底层 mbedTLS/传输错误，并附带本次请求最终主机名、
主 IP、HTTP 版本、TCP 连接耗时、TLS 握手耗时和 curl 的 SSL 后端。URL 只保留主机名，去掉可能
带签名的查询串和完整路径；成功取清单时这些传输指标也会进入 `log.txt`，便于比较“同一版本在
哪个网络、哪个重定向主机失败”。

### 9.1 为什么可以关掉 TLS 校验

与这台机器上的其它自制软件一致(Sphaira 的下载代码同样是 `CURLOPT_SSL_VERIFYPEER 0` +
`VERIFYHOST 0`),原因是**这条技术栈根本没有信任锚**:mbedTLS 设计上不带任何根证书,libcurl 的
Switch 版够不到系统自己的证书库(在 Atmosphere 的 `ssl` 服务后面,libnx 的 `ssl.h` 里能看到
DigiCert / ISRG / GlobalSign 等一长串),而镜像里的 libcurl 是 7.69.1,早于
`CURLOPT_CAINFO_BLOB`(7.71),内嵌 bundle 只能落成 SD 上的文件、还得我们自己负责更新。
(2026-09-18 的决定:关闭校验;2026-09-19 起用清单签名补上内容可信。)

关键不是"连接可信",而是"内容可信":能写进游戏目录的每一个字节都由清单的 sha256 定死,
而清单本身必须先通过验签 —— 见 9.2。中间人换得掉连接,换不出一个能过验签的清单。

### 9.2 清单签名(内容可信的根)

迁移窗口同时维护两套签名。2.4.6 起把同一份 Manifest 发布到 Gitee 与 API：仓库根目录
`agent-manifest.json` 供旧 Manager 发现版本，`packaging/static/agent-manifest.json` 上传 API。
两者逐字节相同，`baseUrl` 和 `manager.url` 都指向 `api.lextuo.com`，旧 Manager 也会从 API
下载实际文件。

- 旧 P-256 私钥在 `~/.switch/acnh-manager-signing-key.pem`,对应
  `data/agent_pubkey.bin`;签名文件仍是 `agent-manifest.json.sig`,格式是
  `openssl dgst -sha256 -sign` 的 DER。它存在的意义是让已经发布的 P-256-only Manager
  能验证清单并升级到过渡版。
- 新 Ed25519 私钥在架构白皮书固定的 `~/.switch/acnh-signing-key.pem`,对应仓库内 32 字节
  原始公钥 `data/agent_ed25519_pubkey.bin`;签名文件是
  `agent-manifest.json.ed25519.sig`,固定 64 字节。签名输入不是裸 JSON,而是:

  ```text
  "ACNH-MANAGER-MANIFEST-v1" NUL || exact manifest bytes
  ```

  领域前缀避免把 Manager 清单签名与授权 grant、权限快照或其他 Ed25519 用途互换。
- 过渡版及之后携带 Ed25519 公钥的 Manager **只接受** `.ed25519.sig`。Ed25519 签名缺失或验签
  失败时直接拒绝清单,不能降级到旧 `.sig`;只有构建里从未嵌入 Ed25519 锚点的旧版 Manager
  才走 P-256。旧 `.sig` 仍会随每次发布生成,因为已经安装的 P-256-only Manager 需要它来升级。
  对当前版本而言,任一侧验证不通过时,清单都不解析、不显示版本、不会下载任何 payload。
- `tools/sign-manifest.py` 每次都同时生成并复验两份签名;`tools/verify-release.py` 同时验证两把
  公钥、两份签名和 NRO 里嵌入的原始公钥字节。
- 发布锁分别记录 `signingPublicKeySha256` 与 `ed25519SigningPublicKeySha256`,让任何密钥变更
  都必须以显式 diff 出现。
- Ed25519 验签使用 devkitPro 固定镜像自带的 libsodium 1.0.20;镜像内的 mbedTLS 2.28 没有
  Ed25519 验签 API,不能把 P-256 路径替换成未经验证的手写实现。
- Switch applet/hbl 环境没有 libsodium 默认 sysrandom 所需的常规系统随机设备。Switch 构建在
  首次 `sodium_init()` 前注册由 libnx `randomGet()` 支持的 `randombytes_implementation`;它使用
  内核种子 ChaCha20,不依赖 devoptab 或文件系统。不能省略这层替换,否则后台更新检查线程会在
  `randombytes_sysrandom_stir` 中 `abort()`。

换私钥等于换身份。旧 P-256 公钥删除前,必须先确认最低支持的 Manager 版本已经包含 Ed25519
验证器,再完成版本覆盖审计;这段兼容窗口不能只凭“新版本已经发布”就提前结束。

### 9.3 界面行为

- **启动时静默检查一次**:有新版首页自己变成"更新到 X";失败静默降级为内置版本
  (原因只进 `log.txt` 与详情页,不打扰玩家);
- 首页把焦点移到「检查更新」后按 `A` 进入更新中心。一次清单请求同时展示 Game Agent 与
  ACNH-Manager 两个条目,不提供"全部更新",由玩家逐项选择;
- Game Agent 条目沿用原来的安装确认、门控、校验、回滚路径;ACNH-Manager 条目从同一份已签名
  清单取得新 NRO 的 HTTPS 地址、版本、大小与 SHA-256,下载后再核对 NRO 身份和 NACP 显示的版本,
  只有全部一致才原子替换标准路径 `/switch/ACNH-Manager/acnh-manager.nro`;
- Manager 替换完成后,界面按**实际程序身份**决定收尾动作:只有进程确实由已安装的 HOME 快捷方式
  以 Application 模式启动时,才显示 `Ⓐ 立即重启本程序` 并在清理后调用 `appletRestartProgram()`。
  从相册/hbl 启动时只显示 `Ⓐ 退出后，从相册打开新版吧`,正常结束 applet 并回到主界面,玩家再从相册打开新版本。
  相册模式禁止使用 `envSetNextLoad()` 做 Manager 自更新后的链式重启:hbl 整个相册会话复用同一
  进程,链式启动会重新占用尚未销毁的显示层,2.4.4 真机已复现为点击“立即重启”后黑屏。
- Manager 下载在独立工作线程运行,替换完成后提示退出并从相册重新打开;界面不因 HTTPS 握手或
  数 MB 下载而冻结;
- 检查跑在工作线程上,**整个界面在检查期间照常响应**(改之前是同步调用,整个 App 会卡住数秒);
- 远端清单只在**比本机已装版本更新、并且门控接受本机构建**时才会成为安装来源(规则是
  `net/update_policy.hpp` 里的纯函数,由主机测试钉住):更新就是"下载 → 按清单校验 → 安装"。
  只"更新"但不再覆盖本机构建的版本**不会**顶掉自带发布,而是如实显示"新版 X 不支持当前游戏
  版本";否则一台本来可用的机器会被自己的更新检查判成"不支持"(2026-09-20 真机复现);
- 最近一次成功验签的远端清单会保留在会话内。安装、卸载、Agent 跟随安装、快捷方式安装/删除、
  语言切换等任何重新执行 `Collect()` 的路径，都会用当前安装记录重新判断远端来源；没有记录时
  以 Manager 内嵌版本为比较基线。因此卸载后不会退回内嵌旧版，也不会为了恢复选择而强制再联网。
  后续联网检查失败也不会撤销上一份已验签清单；更新中心如实显示失败并要求重新检查，已验签版本
  仍可作为本地回退来源；
- **安装期间有进度页**:引擎在帧循环线程上跑,所以 `Page::Progress` 在第一字节之前先画一帧、
  每处理完一个文件再画一帧(`BeginProgress`/`UpdateProgress`),这张页面上没有可点的控件、也不
  处理按键——它只是把"应用卡住了"变成"正在处理 subsdk9(1/3)";
- 工作线程建不起来(例如 `threadCreate` 返回 `0x1759`)也按失败上报,而不是让按钮变成"按了没反应"。
- 详情页的「日志」行可直接点击或按 `Y` 打开只读日志页。日志页底栏在关闭状态显示 `Y 开启日志`，
  开启状态显示 `X 关闭日志`：分别创建/删除 `/switch/ACNH-Manager/log-on`，并立即启停本次运行的
  日志 sink，不需要重启。开启后只记录从该时刻起的日志；日志页隐藏常规页眉，只保留一条
  44 px 标题栏和 34 px 底栏，正文使用专用 12 px 小字号和紧凑行距，尽可能在一屏展示更多内容。页面默认
  显示最新内容，`上` / `下` 和左摇杆可按原始日志行向前/向后滚动；方向键每次移动 1 行，
  左摇杆每步也移动 1 行但使用四倍重复频率，因此长按整体约为四倍速；日志不套中间卡片，直接铺满标题栏与底栏之间，仅保留左右
  少量安全边距，行间不再额外留空，长行按屏幕宽度换行。日志页按 `-` 或点击底栏的
  `- 清空当前日志` 会立即截断当前 `log.txt`、清空屏幕并把写入偏移归零；历史日志
  `log-history.log` 不受影响，日志开关状态不变，之后产生的新日志继续写入。发布版只在卡上有
  `/switch/ACNH-Manager/log-on` 时从启动阶段写日志；页面会直接显示当前状态和 `Y` 开关。

### 9.4 语义边界

- **检查失败不影响安装**:装什么由内嵌(或开发通道)清单决定,联网只提供"有没有更新的版本";
- 2.4.6 起的默认目标是
  `https://api.lextuo.com/acnh/releases/agent-manifest.json`。2.4.6 之前的 Manager 仍从
  Gitee 读取同一份最新 Manifest，再按其中的 API URL 下载；
- 根清单可带可选的 `manager` 自更新对象;NRO 内嵌的清单刻意不带它,避免"NRO 包含自身未来
  哈希"的循环。远端没有该对象时,更新中心只把 Manager 一行标成"更新信息不可用",不影响检查
  Game Agent 或继续安装;
- 地址是编译期常量:旧版 Manager 固定读取 Gitee 镜像，2.4.6 及之后固定读取 API；
  后续换地址仍需重新发布 Manager NRO。

## 10. 退出路径与 hbl 的进程复用

相册里的 hbl 加载器**整个相册会话只用一个进程**:它把每个 NRO 重定位到同一进程里跑,
NRO 返回后就在原地换下一份代码。任何没交还给系统的资源都会留在那个进程里,跨 NRO 累积。

真机实测(2026-09-17,同一相册会话):连续"启动本应用 → 退出"到第三次时,返回加载器菜单那一步
只剩黑屏;此时应用自己的日志是完整干净的(`ui: first frame done` → `ui: loop exited` →
`app: exiting`),hbl / 相册进程仍然活着,系统连主界面都画不出来(按 Home 后是黑屏/白屏),
`capssc` 截屏全黑——也就是说进程没崩,是显示资源被耗尽了。第一、二次退出都正常;同一台机器上
换成"每次退出后都回主界面"(下面的 exit mode)连续六次启动/退出都干净通过。

代码层面的解释:libnx 启动时(`__nx_win_init`)通过 `appletCreateManagedDisplayLayer` 向 applet
管理器申请一个受管显示层,退出时只调用 `viCloseLayer`(关闭该层的缓冲队列),而**受管层的销毁
由 applet 管理器在 applet 终止时执行**(`vi:m` 的 `DestroyManagedLayer`,由 am 的
DisplayLayerManager 在 applet 结束时调用)。hbl 复用进程这一件事,让"每次加载都新建一层、
但只有 applet 结束才回收"变成了累积;同样的路径对所有 NRO 都成立,不只是本应用。

因此本应用在 `source/main.cpp` 里定义 `__nx_applet_exit_mode = 1`:退出时走 applet 的退出
命令(与 DBI 的做法一致),让 applet 管理器终止这个 applet 并回收它持有的全部资源。代价是
退出后回到主界面而不是回到加载器菜单,这是有意的取舍——相册黑屏对玩家的代价大得多。
2026-12-01 又确认 Manager 自更新后的“立即重启”不能借 `envSetNextLoad()` 绕回 hbl:相册会话仍会
复用旧进程,2.4.4 当场黑屏。现在只有 HOME 快捷方式 Application 才重启;相册模式完成后只提供
“退出后，从相册打开新版吧”,由系统正常销毁该 applet。

验证方式(真机):连续做"主界面 → 相册 → Sphaira → ACNH-Manager → 退出"六次以上,每次退出
都应干净回到主界面,过程中不出现黑屏/白屏;对比基线是同一台机器上 `__nx_applet_exit_mode = 0`
的构建,它会在第 3~4 次退出后让相册黑屏。

排查这类问题时的**取数方式**(不用保存副本):hbl 本体就在卡上 `/atmosphere/hbl.nsp`
(PFS0,里面是 `main`(NSO)与 `main.npdm`),用工作区里的 `src/hactool` 解开就能看它的 NSO /
NPDM —— 我们核对加载器自身的退出与显示行为时解过一次;解出来的二进制属过程材料,不入库。
