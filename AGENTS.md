# ACNH-Manager — AGENTS.md

本文件是 `src/acnh-manager` 的专属规则;它是 acnh-agent 的官方安装渠道(自制 NRO 应用),属于工作区
(`/Users/leo/Documents/switch 金手指`)的独立 Git 仓库。环境级事实(Docker 镜像、密钥政策、
Switch 构建纪律)与跨仓库命名规则见工作区根 `AGENTS.md`;产品侧定稿方案见
`../../docs/acnh_manager_plan.md`(开工前必读,本文只写仓库内规则)。

## 定位与边界

- 系列级产品壳:面向 Switch / Switch 2 上的动物森友会作品,**当前仅支持 ACNH 3.0.3**;对外文案
  (`README.md`、商店条目)必须写明这一点。
- 命名:`acnh-` 家族前缀(`nh` = Nintendo Homebrew),显示名 `ACNH-Manager`。
- 写入 SD 的位置是对外契约,单一来源是 `docs/architecture.md` 第 2 节(改路径前先改那份文档,再改代码与商店 manifest)。
- 存档操作只在 ACNH 完全关闭后通过官方 Device Save 文件系统执行；运行期修改仍属于 Game Agent。Manager 负责整份存档导入、可选的前置备份和恢复点，不管理 cheat 文件、不自动部署、不自动上架。

## 构建

```bash
./tools/build.sh              # 开发构建(默认带开发期专用件:各探针 + `ui-text` 文本界面),固定镜像
./tools/build.sh --release    # 发布构建:开发期专用件一律不编译进去(见 Makefile 的 DEV_AIDS)
```

**开发期专用件受编译开关控制**(`Makefile` 的 `DEV_AIDS`,默认 0;`tools/build.sh` 默认开、`--release` 关):
`source/probe.cpp` 的全部探针(M0 环境 / 写盘 / 触摸 / fs 会话 / 大文件)与它们的开关文件检查、
`source/ui/text_ui.cpp` 的文本界面回退、`dev-pause` 分段暂停。开关打开时构建戳会带 `+devaids`,发布件
不带;`tools/release.sh` 用 `--release` 构建,并在发布前 `grep` 核对 NRO 里不含探针字符串。

**`log.txt` 的启动初态由开关文件决定，运行时也可在日志页按 `Y` 切换**(`source/log.hpp` 的
`LogWanted` 决定启动状态，`Log::SetEnabled` 负责运行时 sink):
日志每行都是"开→写→flush→关",一次启动的日志量在真机上约 2.2 s,所以不写时启动黑屏从约 2.7 s 缩到
约 0.8 s(数据见 `docs/device-acceptance.md`)。规则两条:**开发构建一律写**(探针、计时行与各种诊断
只存在于这个文件里);**发布构建只在卡上有 `/switch/ACNH-Manager/log-on` 时才写**(文件存在即可,
不看内容 —— 与其它开关文件同一套协议)。日志页按 `Y` 开启、按 `X` 关闭；分别创建或删除该开关，
并立即启停当前进程的日志 sink，不需要重启；开启后只记录从该时刻起的行，启动阶段已经过去的行无法补录。发布件在开关缺席时
**既不创建也不删除** `log.txt`(别人留下的那份保持可读,不会被截成空文件)。

Docker socket 受沙盒限制,需 escalation;构建成功不等于授权部署,真机安装/测试由用户手工执行。
链接依赖(见 `docs/architecture.md` 第 7 节):`-lfreetype -lharfbuzz -lpng -lbz2 -lz -lnx`。

## 验证

声称完成前至少跑:① `make -C tests`(主机侧单元测试,纯逻辑改动必跑);② `./tools/build.sh` 必须零警告通过;
③ `python3 -m py_compile tools/*.py`;④ 涉及真机结论时,用 `python3 tools/summarize-spike-log.py <日志>` 复核
(它按当前判据给出 PASS/FAIL)。
⑤ 改过文案表必须跑 `python3 tools/check-i18n.py`:它校验 `StringId` 枚举与 `strings.cpp` 的表**逐条同序**
   并打印条目总数(`make -C tests` 也会调用它)。

## 仓库托管与 GitHub Release

- 本仓库的唯一源码远端是 GitHub:`https://github.com/acnh-game/acnh-manager`,remote 名为
  `origin`。不再推送 Gitee,不维护 Gitee raw、tag、Release 或镜像；`packaging/listing.json`
  的 `url` 指向公开 GitHub 仓库。
- **`acnh-agent` 是私有 GitHub 仓库**,其源码、tag、Release 附件、raw 链接和 Actions 产物均
  需要认证。Manager 的公开构建、公开发布物与用户路径不得依赖这些地址；Agent 的可执行负载只
  通过公开的 `api.lextuo.com` 版本化路径分发，公开的 Manager 仓库只保存可审计的签核证据。
- **`packaging/agent/` 是 Agent 的公开历史发布档案**。`acnh-agent` 私有且不能在公开环境查看，
  所以该目录中的 `subsdk9`、`main.npdm`、版本/清单与签名证据全部保留,不得清理或改写。已有
  版本目录永久不变；正式发布新 Agent 版本时按相同格式追加新目录,并同步锁定、导入 `data/`
  和 API。正式 Manager 发布可以同时引入一个新 Agent 版本。
- **三个发布面各司其职**:
  - GitHub 源码与 tag 保存可审计的版本记录;
  - GitHub Release 正文说明保存正式 Manager NRO,并供官方 Homebrew App Store 更新机器人发现；
  - `https://api.lextuo.com/acnh/releases/` 的签名 Manifest、Agent payload 与版本化 Manager
    NRO服务 Manager 自更新和 Agent 独立更新。
- **Manager NRO 是 Release 附件,不是 Git 跟踪文件**。仓库和 `packaging/nro/` 不保存任何 Manager
  `.nro`; `tools/release.sh` 只把最终产物暂存到被忽略的 `build/release/acnh-manager-<版本>.nro`。
  API 地址是
  `https://api.lextuo.com/acnh/releases/manager/acnh-manager-<版本>.nro`；商店资产地址是
  `https://github.com/acnh-game/acnh-manager/releases/download/v<版本>/acnh-manager-<版本>.nro`。
- **发布顺序**:先提交会被嵌入或用于认证的输入，再从干净树用
  `tools/release.sh --manager-only` 生成无 `-dirty` 的正式 NRO；提交签核记录并推送唯一 GitHub
  远端和 tag。先
  `publish-static-release.py --nro ... --apply` 上传并回读 API；再
  `publish-github-release.py --nro ... --notes-file ... --prepare` 建 draft并验证唯一附件；人工
  检查后 `publish-github-release.py --publish`。发布工具要求 `main`/远端 tag 同点、NRO 带
  `+release`、无 `-dirty`、源码哈希与签名摘要均匹配；完整 `tools/release.sh` 直接打出的脏候选
  不能上传。不要提交手工商店 PR,先等待更新机器人根据稳定
  Release 创建 `[auto]` PR；只有机器人未处理时才按 `docs/release-process.md` 手工兜底。
- **Release 正文是公开商店更新文案**。更新机器人会抽取正文形成 `pkgbuild.json` 的 changelog，
  因此使用简短中英文用户说明，不写私有 API 域名、内部部署、工具代称或调试细节。Release 必须
  正式发布且非 prerelease；只附一个同名 NRO，不附 `.sig`、`.sha256` 或其他二进制，校验值写到正文。
- `gh` 与 GitHub 远端走 HTTPS,凭据是钥匙串里的 token；沙盒联网需 escalation。Gitee 已退出
  Manager 发布链，2.4.6 以前只查 Gitee 的客户端不再发现新版本。官方商店 PR 与 Release 公共正文
  仍不得提及运行时私有发布域名。
- **官方商店每个 Manager 版本使用新 PR**：正常情况下由更新机器人从正式 Release 创建
  `[auto]` PR。禁止继续修改旧的已关闭或待处理 PR；旧的手工 Manager PR 若被新版本取代，应关闭
  并删除旧分支，不能把新版本元数据追加到旧 PR。

## 纪律

- 只读参考 `src/libnx`、`src/Atmosphere-src`、`src/acnh-agent`;不要在本仓库复制它们的源码。
- 内嵌 payload 只能来自 acnh-agent 通过门控的发布产物:**发布走 `tools/release.sh`**(容器内现场构建
  agent 发布版,agent 仓库只读、`dist/` 不被碰),由导入工具验证 Agent 的 `release.json.sig`
  后写入 `packaging/agent/<版本>/`(发布记录,原始文件名,当前发布还含签名证据)与 `data/`
  (bin2s 构建输入,必须带 `.bin` 后缀)。不得手工拷入未校验的二进制;
  发布后跑 `tools/verify-release.py --nro acnh-manager.nro` 核对四处一致。
  2.4.6 起 `tools/publish-agent-channel.sh` 已停用；后续 Agent 更新必须经正式发布、
  `build-release-manifests.py` 生成 API 清单并上传 `api.lextuo.com`。
  **Manager 只把 Agent 签名、被签名清单覆盖的文件哈希和目标 title/build 当安装门槛；
  Agent 版本、协议、ABI、dirty、build flags 只是元数据**。未来已签名 Agent 不应要求同步升级
  Manager；严格 release 构建策略由 acnh-agent 自己的发布审计执行。
- 过程性材料(spike 日志、截图、构建输出)放已忽略的 `build/scratch/`,不进 `docs/`。
- **Manager/Agent 发布链与指南站解耦**：页面直接读取 API 的签名 Manifest，
  `src/acnh-chat-code-guide` 不保存发布二进制或发布元数据。Manager/Agent 发布不得修改、
  构建、提交、部署或检查指南仓库/站点；只有指南页面自身变化时才由指南仓库独立维护和部署。
- 新增/改名/删除工具或文档时,同一次改动内更新 `docs/tools-guide.md` 与本文档导航。
- **退出路径不许改回"返回加载器"**:`source/main.cpp` 必须保留 `__nx_applet_exit_mode = 1`。
  hbl 整个相册会话只用一个进程,退回加载器会把 applet 的显示层留在进程里累积,数次启动/退出后
  相册直接黑屏(真机复现;机制与验证见 `docs/architecture.md` 第 10 节)。
- **触摸判定必须用"按下期间的最后坐标"**:`hidGetTouchScreenStates` 在松手那一帧没有坐标
  (count=0),拿它做拖拽判定会让每次点击都变成"滑动"而静默失效。规则只能在
  `source/ui/action.hpp` 的 `TapTracker` 里改,并由 `tests/host_tests.cpp` 固住。
- **首页焦点跟随三层布局**：`上` / `下` 只在主按钮、检查/卸载行、快捷方式行之间移动；
  `左` / `右` 只在该行的按钮之间移动，到边缘不环绕，禁用项不进入。导航以
  `ui/action.hpp` 的按钮矩形为事实源，规则在 `source/ui/home_state.hpp`，由主机测试覆盖，
  输入层不得另写一套线性循环。主按钮原本禁用、联网检查后变为可用时，如果焦点正在
  「检查更新」，焦点必须同步移到主按钮；用户已选中的其他按钮不得被抢焦点。
- **安装前只检查目标游戏是否运行**：解析 CNMT 后按 `ApplicationIdOf` 归一到本体 title id，再查
  `pmdmntGetProcessId`。禁止改回 `pmdmntGetApplicationProcessId` 的“任意应用”判断：HOME 快捷方式
  会让 ACNH-Manager 自己成为 Application，而安装游戏 B 时游戏 A 在后台也不应冲突。
- **Game Agent 的兼容性只看已安装 build，不看在跑进程**：门控以 `ns` 版本和 `ncm` 更新包内容 id
  为准；安装升级包后游戏若仍停在旧版本，`dmnt:cht` 的 ModuleId 不同只能给出“先关闭游戏”的行动提示，
  不得把已安装的受支持版本判成不支持，也不得阻止进入安装流程。真正写 Agent 文件前必须重新查询
  目标游戏进程的 ModuleId；旧 build 仍在运行就不写盘，并提示用户关闭游戏后重试。
- **画出来的按钮必须能点**:每个可见控件都要在同一次改动里进 `m_actions`(页眉标签页、页脚
  提示也算),且命中矩形与绘制几何来自同一个布局函数;只读页要清空动作表,否则会点中上一页
  遗留的按钮。真机踩过这两条(`docs/architecture.md` 第 7 节)。
- **页眉的键位语义**:`L` / `R` 在"给人看"的页面之间**循环**(状态 → 详情 → 功能说明,两头环绕;
  环的顺序与页眉绘制顺序一致,规则在 `ui/header_tabs.hpp` 的 `CyclePeerTab` 里,主机测试钉住);
  `＋` 是**模式键**(安装页排他,`B` 才能出),不进环;`－` 可直达功能说明。页眉徽标写"这个键会
  做什么":环的两端戴 `Ⓛ` / `Ⓡ`,环中间那一页**不戴徽标**(没有键直达它)。**安装页要把 `L`/`R`/
  `＋`/`－` 全部吞掉**——它隐藏了标签页,而这些键都挂着页眉入口,不吞就会在玩家手里还拿着包
  (占位与已打开的卡上文件)时把他带走,而且不走 `LeaveGameInstall()` 的清理。
- **开发通道只许留在开发机上**:`/switch/ACNH-Manager/dev-manifest.json` 与 `payload/` 是
  `tools/make-dev-manifest.py` 生成的调试素材,正式通道(内嵌发布)优先,它们只在"内嵌通道不可用
  且详情页显式允许"时才被读取。**发布包、商店包与用户卡上都不得包含这两个**;
  开发卡上的这份必须与当前发布版一致(刷法:把 `packaging/agent/<版本>/` 的三个产物与
  `manifest.json` 推到 `payload/` 与 `dev-manifest.json`),避免回退时装到过期 payload。
- **交给 `fs*` 的缓冲必须自己盖住整个声明窗口**:`fs*` 按声明长度 `FS_MAX_PATH`(0x301)映射一段
  页对齐 IPC 窗口,所以 `[buf, buf + FS_MAX_PATH)` 必须落在**那块缓冲自己的字节里** —— 路径落在
  映射末尾 0x301 字节内就会得到 `0xD401`(`InvalidMemoryState`),看着像"卡或会话坏了",实际是
  缓冲位置。做法:路径先复制进 `util::FsPath`(`source/util/fs_path.hpp`);缓冲是数组时(局部变量
  或结构体成员,如 `Log::Sink::path`),数组本身也必须 ≥ `FS_MAX_PATH`,并用 `static_assert` 钉住
  尺寸。引擎、环境探测、主程序、日志与开发开关检查都照此办理(真机根因与追踪数据见
  `docs/architecture.md` 第 4.2 节)——**新加的调用点同样必须**(2.0.0 的本机文件来源与"读挂载
  内容里的一个文件"两条都漏了这条,真机上 47 次打开里 5 次 `0xD401`,按同一循环重跑 60 次为 0);
  唯一例外是演示用的 `probe.cpp`,它故意把裸指针交给 `fs*`。
- **发布清单只保留 API canonical 副本并双签**:`build-release-manifests.py` 写
  `packaging/static/agent-manifest.json`；`tools/sign-manifest.py` 默认在该文件旁生成 P-256
  与 Ed25519 签名。当前客户端只接受 Ed25519，P-256 只服务已安装的旧 Manager。私钥都在
  `~/.switch/`、600、不入库、要备份；
  公钥 `data/agent_pubkey.bin` 与 `data/agent_ed25519_pubkey.bin` 入库并编进 NRO。
- **API 上传完成后才能公开发布 GitHub Release**：先通过
  `publish-static-release.py --nro build/release/acnh-manager-<APP_VERSION>.nro --apply`
  上传并公网回读 API 的 NRO、清单和签名；再用 `publish-github-release.py` 建 draft、核对唯一
  附件并正式发布稳定版。最后运行 `check-distribution.py --nro ...`，它核对 API、GitHub Release
  与官方商店，不访问指南站；官方商店 PR 落后只标为 PENDING。
- **只发布 Manager 必须走两阶段标准流程**：先运行 `tools/release.sh --prepare-forwarder`，
  提交 `data/forwarder_nsp.bin` 与 `data/forwarder_nsp_meta.bin`；再从干净树运行
  `tools/release.sh --manager-only`。后者从 `packaging/agent-lock.json` 复用已发布 agent，
  不要求 agent 当前 HEAD 与发布锁一致，也不重建 agent；它只允许使用已提交且
  `displayVersion == APP_VERSION` 的 forwarder。若直接在同一次构建里改 forwarder，最终 NRO
  会带 `-dirty`，两种命令都不能替代这个两阶段步骤。
- **工作线程的栈必须页对齐**:`threadCreate` 对调用方给的栈要求 `0x1000` 对齐,否则直接返回
  `LibnxError_BadInput`(`0x1759`),而且只在真机显现(`source/net/update_task.cpp`)。

## 语言约定

- **源码性质的文件全英文**(注释也算):`source/`、`tests/`、`tools/`、`Makefile` 里的注释、日志、
  诊断与脚本输出一律英文 —— 改动别人的英文文件时不要混进中文。
- **例外是 i18n**:`source/i18n/strings.cpp` 的中文列是产品数据,允许保留(全仓库仅此一处)。
- 另外两处中文是**数据而不是文案**,同样保留:测试里当夹具用的真实游戏名
  (`tests/host_tests.cpp` 的 NACP 标题)与真实资产路径(`tools/make-qr.py` 的 `小程序码.jpg`)。
  除此之外新出现的中文都算违规,改文档不要改这条。
  文档类文件(`AGENTS.md`、`README.md`、`docs/**`)不受限制。
- 新增用户可见文案一律进 i18n 表(两列都填),不要在代码里直接写中文句子 —— 安装引擎与网络层
  用 `i18n::Text` / `i18n::Format` 取文案,语言由 `i18n::SetLanguage` 跟着界面语言走。

## 文案原则(界面用语)

界面分两层:**首页只讲"现在怎样 + 会发生什么",专业信息一律进详情页**。下面每条都来自真机试用
里被指出过的问题,改动文案时逐条对照。

- **产品名称按语言写 `动森 Game Agent` / `Game Agent`**:它指运行在游戏内的增强组件。
  中文在没有紧邻游戏名称时保留“动森”前缀;英文不再加 `ACNH` 前缀;当前仓库、文件和协议标识仍是 `acnh-agent`。用户文案
  不要单独写 `agent`,也不要引入 `ACNH-Agent`。改代码标识要另做兼容迁移,不能和文案改名混在一起。

### 首页(写给普通玩家)

1. **状态说事实,按钮说动作。** 状态行只陈述现状,不要写"重装一次即可"这类提示 —— 用户想修
   会自己按按钮。反例:*需要重新安装一次,重装即可*;正例:*现在安装的 Game Agent 不是当前发布版本*。
2. **不出现内部概念。** 门控 / 清单 / payload / exefs / NRO / sha256 / state.json / 内容 id /
   ModuleId 都不许出现在首页;标签一旦需要用户先学一个概念就不合格。反例:*现有覆盖文件*、
   *把游戏目录里的文件换回正确版本*;正例:*已安装的文件*、*删除已安装的文件*。
3. **一行一句,能删就删。** 首页只保留一句状态 + 一行版本号。反例:*3 个文件已校验*(用户不关心
   装了几个文件);也不要保留"点屏幕或按对应按键"这类教学句 —— 每个控件自带键徽章就够了。
4. **只展示影响判断的信息。** 版本号、是否有新版、能不能装 —— 这些会影响用户决策;文件数量、
   校验方式、内部编号不影响,放到详情页。
5. **同号也要能区分。** 当两种状态可能长得一样(版本号相同、构建不同)时,带上短标识:
   状态行用 `版本号(哈希前缀)` 的形式,而且用**安装器判定用的那个哈希**,不要另造标识。
6. **同一个词只表示同一件事。** 卸载/删除、安装/重装不要混用;用户界面统一使用 `Game Agent`。
7. **失败给原因和去处,不给堆栈。** 一句话说清失败,并指向详情页/日志;首页不贴原始报错。
8. **漏看就会出错的消息不上二线。** 有一类信息不是安装状态,而是会改变结果的事实 —— 例如游戏
   目录里还留着会冲突的旧金手指代码,它和 Game Agent 走同一条游戏内输入通路。这类消息必须出现在首页
   状态行下方,不能只放详情页:用户不会为了一件"可能有问题"的事去翻页。写法上说**问题是什么**
   (冲突的代码,不是"有个文件"),再说**东西在哪**(绝对路径),否则用户拿到了警告也无从处理;
   详情页同时保留一行(见第 10 条)。
9. **中英两列同等通俗。** 英文列不是"开发者英文":`Not available` 可以,`Gate blocked` 不行。

### 详情页(写给我们自己排查)

10. **专业信息是"下沉",不是"删除"。** 首页删掉的都要在详情页能找到:检测结果/原因、内容 id、
   内嵌 Game Agent 版本与 commit、安装记录与哈希、运行模式、日志路径、旧金手指冲突、开发开关。
11. **首页的承诺必须在详情页兑现。** 首页写"原因写在详情里",详情页就必须真的有那一行 ——
    实测踩过:文案承诺了,页面里却没有。
12. **诊断原文保留原样。** `state.json`、`payload`、`sha256`、`CA bundle`、`libcurl`、`socket`
    这类词只在详情页与 `log.txt` 出现,是排查锚点,不要为了"通俗"把它们改掉。

### 与文案配套的视觉语义

- **颜色只表达状态**:青绿 = 可以操作(还没装,邀请用户装)、绿 = 一切正常、琥珀橙 = 需要注意
  (版本不支持/需要重装)、红 = 操作失败。颜色不承担别的含义。
- **警告用琥珀橙,不许用红**。红只留给"操作失败"(`kBad`),警告(`kWarn`,色相约 40°的琥珀橙)
  是"需要注意/可能冲突" —— 用红会让用户以为已经出错了。旧的 `kWarn` 色相偏红(约 24°),在电视上
  被读成红色,已改。
- **按键徽章代替文字提示**:控件上画 Ⓐ/Ⓧ/Ⓨ 徽章,页脚只保留 `Ⓑ 退出/返回`;不写"按 A 确认"。

## 目录规划

- `source/`:应用本体。M0 的探针(`main.cpp`/`probe.*`)不是一次性代码——`probe.*` 在 M1 演进为
  环境检查模块,`main.cpp` 的控制台壳将来换成界面壳。
- `source/version.hpp`:运行中的版本号,由 Makefile 的 `APP_VERSION` 经 `-DACNH_APP_VERSION`
  注入(和构建戳同一条路);清单门控的 `app.minVersion` 校验、日志与文本界面都用它。
  **不要在别处再写死版本字符串** —— 漏改一处就会用错版本去校验清单。
- `source/manifest/`:清单解析与校验(纯逻辑,可主机测试);`source/install/`:门控判定、安装决策、
  写盘引擎与 `state.json`(判定部分同上),外加从发布端取 payload 的 `network_source.*`;
  2.0.0 的通用安装器在同一目录下另起一组,判据是"能不能脱离真机测":
  **纯逻辑(由 `tests/host_tests.cpp` 钉住)**:`container.*`(PFS0/HFS0 解析、`.msp` 拒绝)、
  `install_task.*`(按字节的进度、取数区间、`install-task.json`)、`nca.*`(CNMT 与 NCA 头解析、
  distribution 位改写)、`package.*`(容器+CNMT+票据 → "这是什么",以及跳过判定)、`options.hpp`(默认值)、
  `title_name.*`(包里的名字用哪一种语言显示:App 界面语言优先,主机系统语言的写法另起一行)、
  `icon_file.*`(封面取控制内容里的哪一张图:同样按 App 界面语言挑,退到英文图与任意一张)、
  `ncz.*`(NSZ/XCZ 里一个压缩内容的表:分节、可选块表、负载起点,以及分节再加密用的 counter);
  **设备侧**:`nca_crypto.*`(spl 现算 NCA 头密钥、头解/加密)、`content_install.*`(ncm 占位/写入/
  Register/收尾/回滚、存储余量)、`nx_services.*`(libnx 没有的 `es`/`ns` 裸 IPC)、
  `source_local_file.*`(SD 文件来源)、`source_http_client.*`(下载来源:Range 探测 + 精确 Range 读)、
  `util/swkbd.*`(系统软键盘);后续的 `http_server.*` / 上传来源 / `ui/*` 同样落在这里;
  `source/payload/`:内嵌发布通道(读 `data/` 里 bin2s 生成的符号,含验签用的公钥);
  `source/ui/`:界面层;`source/net/`:联网检查(`http.*` 唯一传输、`signature.*` 验签、
  `update.*` 取清单+验签+解析、`update_policy.hpp` 决定"这份远端清单能不能当安装来源"、
  `update_task.*` 工作线程)。
  界面层里这几块纯逻辑单独成头文件、由主机测试钉住:`ui/action.hpp`(`HitTest`/`MoveFocus`/`TapTracker`)、
  `ui/header_tabs.hpp`(页眉标签页几何:绘制与命中矩形共用)、`ui/home_state.hpp`(首页八态分类)、
  `ui/settings.hpp`(`settings.json` 的往返:界面语言必须活过重启与卸载)、
  `ui/footer_version.hpp`(干净发布显示本地化版本号,开发/脏构建保留完整构建串)——
  改规则时先改头文件与 `tests/host_tests.cpp`。
- `source/third_party/`:vendored 第三方源码(**只放上游原文件,不本地修改**),每个目录一个库,
  来源 URL / commit / sha256 / 许可证记在同目录 `README.md`,并由 `tools/verify-release.py` 核对:
  `picohttpparser/`(HTTP 报文解析,MIT)、`qrcodegen/`(QR 编码,Nayuki C 版,MIT)。2.0.0 的
  通用安装器用它们做上传页面与二维码;页面防熄屏的两段短视频 data URI 取自 NoSleep.js v0.12.0,
  只保留媒体与精简包装(MIT,许可证见 `nosleep-media-LICENSE`)。细节见
  `docs/game_installer_design.md` 第 3、8 节。
- `data/`:内嵌发布清单与 payload 的 bin2s 构建输入(由导入工具生成,入库),外加
  `data/agent_pubkey.bin`(旧 P-256 验签公钥,由 `tools/make-signing-key.py` 生成)、
  `data/agent_ed25519_pubkey.bin`(32 字节 Ed25519 公钥,由
  `tools/make-ed25519-signing-key.py` 生成)、`data/qr_miniapp.bin`
  (《森友物码册》小程序码的模块矩阵,由 `tools/make-qr.py` 从 miniapp 仓库的 `resources/小程序码.jpg`
  采样而来),以及一个额外子项:桌面入口 `data/forwarder_nsp.bin` 由
  `tools/build-forwarder.py` 从 `packaging/forwarder/hbl-3.0.0/` 的固定源码在 devkitPro 容器中
  现场编译 loader,再交给 `tools/make-forwarder-nsp.py` 构造三个 NCA 并打包;它由 bin2s 编进 NRO。
  旁边的 `data/forwarder_nsp_meta.bin` 是构建自检读取的来源/内容 id/哈希记录,不供运行时使用。
- `packaging/agent/<版本>/`:公开历史发布档案(subsdk9 / main.npdm / acnh-agent.version /
  manifest.json;当前发布的记录另含 `release.json` 与 `release.json.sig`)。这些记录和二进制
  永久保留；已有版本不得清理、覆盖或改写原始 `baseUrl`,未来正式 Agent 版本只追加新目录。
  `packaging/agent-lock.json` 是当前内嵌发布锁。
- `packaging/static/`:唯一保留的 API 正式 Manifest 与两份签名；`publish-static-release.py`
  上传到 `/acnh/releases/`。不再有供 Gitee 发布的根目录副本。
- `build/release/`:被忽略的发布暂存目录，放待上传 API 与 GitHub Release 的最终
  `acnh-manager-<版本>.nro`；仓库不跟踪任何 Manager NRO，也不再有 `packaging/nro/`。
- `tools/`:开发与真机迭代工具(见 `docs/tools-guide.md`)。
- `tests/`:主机侧单元测试(`make -C tests`);`packaging/`:商店打包输入与 `pkgbuild.json`;
  `docs/device-acceptance.md`:真机验收记录。

## 文档导航

| 路径 | 内容/何时读 |
|---|---|
| `README.md` | 项目概览与当前支持范围 |
| `docs/architecture.md` | 架构、版本识别与门控、SD 布局、环境检查(改行为前必读) |
| `docs/game_installer_design.md` | 通用游戏安装器(2.0.0)设计:支持 NSP/NSZ/XCI/XCZ(不做 MSP)、三种来源(SD 文件 / HTTP 下载 / HTTP 上传)、安装选项与校验策略、HTTP 服务端实现(picohttpparser + 自写薄层,含端口策略)、界面文案、真机测试矩阵(动这项功能前必读) |
| `docs/save-import.md` | 游戏关闭后的整份 Device Save 导入、强制前置备份、独立恢复点、Agent 文件隔离与临时 Manager RPC(改存档操作或小程序上传前必读) |
| `docs/island-residents.md` | 离线批量替换动物居民：占用判定、417 对模板、备份/失败边界、任务与 RPC(修改居民或存档格式前必读) |
| `docs/home_menu_and_startup_check_design.md` | 启动自检页(程序位置自愈)与「安装桌面快捷方式」(2.0.0;安装/启动/删除已验收,进程冲突保护已实现并有真机记录) |
| `docs/tools-guide.md` | 本仓库工具的用法与登记 |
| `docs/release-process.md` | 发布流程:导入门控、API 签名源、GitHub Release、商店自动更新与历史 NRO 迁移规则(发布前必读) |
| `docs/release-notes-2.4.3.md` | ACNH-Manager 2.4.3 发布说明：内嵌 Agent 1.15.2、远端更新来源修复、首页焦点、运行日志、HTTPS 诊断、兼容性与验证范围 |
| `docs/release-notes-2.4.4.md` | ACNH-Manager 2.4.4 发布说明：日志运行时开关、Y 开启/X 关闭、底栏对齐、兼容性与升级检查 |
| `docs/release-notes-2.4.5.md` | ACNH-Manager 2.4.5 发布说明：内置 Agent 1.15.4、相册安全退出/快捷方式重启、日志清空与验证范围 |
| `docs/release-notes-2.4.6.md` | ACNH-Manager 2.4.6 发布说明：内置 Agent 1.15.8、API 正式发布源、Gitee 镜像、升级与验证范围 |
| `docs/release-notes-2.4.7.md` | ACNH-Manager 2.4.7 发布说明：内置 Agent 1.15.11、旧配对数据恢复、更新渠道与验证范围 |
| `docs/release-notes-2.5.0.md` | ACNH-Manager 2.5.0 发布说明：内置 Agent 1.17.0、受控相册删除、功能说明页重构、已安装与运行版本判定、升级与验证范围 |
| `docs/release-notes-2.6.0.md` | ACNH-Manager 2.6.0 发布说明：内置 Agent 1.18.0、离线存档备份恢复、居民编辑、启动诊断与兼容性 |
| `docs/store-listing.md` | 商店条目元数据与素材要求(改对外文案前) |
| `docs/device-acceptance.md` | 真机验收矩阵与基线环境(每次真机验收后更新) |
| `../../docs/acnh_manager_plan.md` | 产品定稿方案(跨仓库决策) |
