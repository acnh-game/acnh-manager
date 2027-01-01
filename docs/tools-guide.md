# 工具指南

所有工具都在本仓库根目录运行。需要 Docker 的是 `tools/build.sh`(构建 NRO)与 `tools/release.sh`
(它还要在容器里构建 acnh-agent 的发布版);沙盒里 Docker 需 escalation。
主机侧 `make -C tests` 现在还要能链接 libsodium(用于 Ed25519 测试向量);固定 Switch 镜像已内置
libsodium 1.0.20。
`tools/make-icons.py`、`tools/device-tests.py` 与 `tools/ui-measure.py` 需要带 Pillow 的 Python 运行时
(用 Codex 自带运行时,见工作区根 `AGENTS.md`);其余为纯标准库。`device-tests.py` 还需要真机:
`switch` 可达(sys-agent 6000、其 FTP 6001)、应用已装好、机器停在主界面。

| 工具 | 作用 | 何时用 |
|---|---|---|
| `tools/build.sh` | 在固定镜像 `devkitpro/devkita64:20260219@sha256:1fc388c3…` 里执行 `make`,产出 `acnh-manager.nro` | 每次改完源码构建时 |
| `tools/deploy-nro.py` | 经 sys-agent 的内置 FTP(默认 `switch:6001`)把 NRO 推到 `/switch/ACNH-Manager/`;`--fetch-log` 取回 `spike.log`、`spike-history.log`、`log.txt` | 真机迭代:构建 → 部署 → 启动 → 回读日志 |
| `tools/summarize-spike-log.py` | 解析环境探测日志:打印 `ns` 内容表、`ncm` 的更新标题 version 与 Program 内容 id、`dmnt:cht` 的 ModuleId,按当前判据给出 PASS/FAIL。兼容性只由①ns 版本与②ncm 内容 id 决定;③ModuleId 是运行进程交叉校验,不能单独否决已安装的受支持 build;`fsp-ldr` 相关行仅作历史信息 | 每次真机探测后复核结论 |
| `tools/make-icons.py` | 从两张主图生成三种素材:`assets/icon-org.png` → `assets/icon.jpg`(256×256 JPEG,NACP/hbmenu 图标)+ `assets/icon.png`(256×256 PNG,商店图标);`assets/screen-org.png`(可选,不入库)→ `assets/screen.png`(**848×208** 商店横幅,按 848:208 居中裁带,绝不拉伸填满;主图不在就跳过)。`--source`/`--banner-source` 可指向别处的主图,`--skip-banner` 跳过横幅;需带 Pillow 的运行时 | 换图标/横幅或商店素材时 |
| `tools/build-forwarder.py` | 校验 `packaging/forwarder/hbl-3.0.0/SOURCE.json`,在固定 devkitPro 容器中从 `source/main.c` + `source/trampoline.s` 现场编译 `main`/`main.npdm`,再调用 `make-forwarder-nsp.py` 生成内嵌 forwarder。仓库不保存编译后的第三方 loader 二进制 | 升级 hbl 源码、NRO 图标/版本,或重新发布 forwarder 时 |
| `tools/build-release-manifests.py` | 从当前 Agent 发布锁和 Manager NRO 生成同一份当前版本清单；根目录供 Gitee、`packaging/static/agent-manifest.json` 供 API，两者逐字节相同，`baseUrl` 与 Manager URL 都指向 API | 每次发布 NRO 后、双签以前 |
| `tools/make-forwarder-nsp.py` | 接收 `build-forwarder.py` 刚编译出的 `main`/`main.npdm`,以及由 `nacptool` 和 `assets/icon.jpg` 提供的 NACP/图标,现场构造 Program/Control/Meta 三个 NCA 并封装 PFS0。实现逐项对齐 Sphaira:`BIT(19)` debug capability、NCA section `+8=1`、CNMT `storage_id=5`、RomFS 完整长度写入 IVFC;输出 `data/forwarder_nsp.bin` 与来源/内容 id/哈希记录。只使用 `header_key`,不打印密钥 | 需要直接重建 NSP,或调试 NCA 构造时 |
| `tools/check-i18n.py` | 校验 `StringId` 枚举与 `strings.cpp` 文案表**逐条同序**并打印条目总数(死文案/漏文案会让两边错位);`make -C tests` 已内建调用 | 每次改动 `source/i18n/*` 之后,或本地测试前 |
| `tools/make-dev-manifest.py` | 从 acnh-agent 的 `dist/` 产物生成开发用清单与 payload 目录(`build/scratch/dev-payload/`),保留真实的 `buildFlags`/`dirty` | 开发清单与 payload 联调;因为 SD 开发清单没有网络发布签名,仍只在 App 显式允许开发清单时读取 |
| `tools/deploy-nro.py --push-file <本地> --remote <相对路径>` | 把单个文件推到 `/switch/ACNH-Manager/<相对路径>`(推 payload 与开发用清单用),上传后校验大小 | 部署 NRO 之外的文件时 |
| `tools/release.sh` | 一条命令跑完整条发布链:前置检查(两个仓库干净,agent HEAD 恰有一个 release tag)→ 容器内执行 agent `make release` 并生成签名发布包 → 派生 NPDM → 门控导入 → 构建 forwarder 与 NRO → 生成、双签并镜像 Gitee/API 清单 → 自检 → 商店包;agent 仓库只读挂载,容器里先拷到 `/work` 再构建,不读取它的脏工作树或 `dist/`。发布链不操作指南仓库 | 每次发布;`--skip-agent-build/--skip-nro/--skip-store` 跳过单步,`--allow-dirty` 仅开发期验证链用(打出的 NRO 戳会带 `-dirty`)。`--manager-only` 复用发布锁中的 Agent 与已提交 forwarder |
| `tools/import-agent-release.py` | 发布门控 + 导入:校验 Agent `release.json.sig`、被签名清单覆盖的 NSO/version 哈希、目标 title/build、**NPDM 重放**与 profile 指纹。Agent 版本、协议、ABI、dirty 和 build flags 不作为安装兼容门槛。通过后写 `packaging/agent-lock.json`、`packaging/agent/<版本>/`(含 `release.json` 与签名)和 `data/`。`--nso/--npdm/--version-json/--release-json/--release-signature` 必填,不吃 `acnh-agent/dist/` 里的现成产物 | 发布链的第 3 步;手工单独跑时也要自己给刚构建出来的路径 |
| `tools/publish-agent-channel.sh` | **2.4.6 起停用**：旧流程只改根清单，不上传 API，也不会同步 `packaging/static/`，因此现在直接拒绝执行 | 仅为历史记录；后续 Agent 更新走正式发布、Gitee/API 镜像重建和 `publish-static-release.py` |
| `tools/agent_release.py` | 导入器与最终自检共用验签:Ed25519 领域分离、keyId 钉住、签名清单里的 NSO/version 哈希、目标游戏覆盖；不把 Agent 版本或功能位当兼容性闸门 | 修改 Agent 发布清单、锁字段或验签逻辑时;由导入/自检工具调用,也可由测试直接覆盖 |
| `tools/served_manifest.py` | 远端 Agent 通道清单的共享纯逻辑:添加或剥离旧 Manager 的 `dirty=false` / `buildFlags=2` 兼容视图，并在发布新 Agent 时保留当前 `manager` 自更新对象 | 修改远端清单兼容字段、Agent-only 发布或根清单校验时 |
| `tools/make-signing-key.py` | 生成**旧版**发布签名密钥对(ECDSA P-256,私钥放仓库外,默认给成 `~/.switch/acnh-manager-signing-key.pem`),并把公钥写进 `data/agent_pubkey.bin`。已有私钥时拒绝覆盖,除非 `--force` | 只用于迁移前的既有身份;不要在迁移中重新生成,否则已发布的 Manager 会全部失联 |
| `tools/make-ed25519-signing-key.py` | 在仓库外生成固定路径 `~/.switch/acnh-signing-key.pem` 的 Ed25519 私钥(600),把 32 字节原始公钥写进 `data/agent_ed25519_pubkey.bin`。已有私钥时拒绝覆盖,除非 `--force`;私钥路径不允许落在仓库内 | 过渡版首次启用新授权签名身份时；换钥前必须审计旧公钥覆盖范围 |
| `tools/sign-manifest.py` | 双签指定 Manifest:旧 P-256 `.sig`(精确清单字节)与 Ed25519 `.ed25519.sig`(固定领域前缀 + 精确清单字节)。先核对两把私钥分别与内嵌公钥配套,再分别用 OpenSSL 复验;正式发布只需签根 Manifest，再把签名复制到 API 静态目录 | 每次发布，生成共用 Manifest 之后、push/API 上传之前 |
| `tools/update-manager-manifest.py` | 只向指定 Manifest 写入 Manager 的版本、大小、SHA-256 与 API 版本化 NRO 地址；正式发布由 `build-release-manifests.py` 同时生成两份清单，不单独运行本工具 | 修改单份清单的 Manager 对象做本地诊断时 |
| `tools/release_paths.py` | 发布/商店工具共享的版本化 raw 路径规则：`packaging/nro/acnh-manager-<版本>.nro` 及其公开 URL | 修改商店 update URL、Manager 自更新 URL 或发布布局时 |
| `tools/verify-release.py` | 核对"锁 ↔ 发布记录 ↔ `data/` ↔ 已构建 NRO"四处一致;当前锁验证 Agent `release.json.sig`、NSO/version 哈希与 keyId;同时分别验证 Gitee/API 两份 Manifest 所声明的 Agent 记录与签名，并核对两者保留相同 Manager 自更新对象和 P-256/Ed25519 签名。Agent-only 发布时允许远端已签名 Agent 比当前 Manager 内嵌的锁定 Agent 新。清单只允许旧版 Manager 所需的 `dirty=false` 与 `buildFlags=2` 成对兼容差。`--nro` 时还搜索内嵌清单、三个 payload、公钥与 forwarder NSP，并校验 NRO 构建戳 | 发布链的自检步骤;也可单独挂 CI |
| `tools/check-distribution.py` | 发布后的 Manager/Agent 自有渠道检查：比较本地版本化 NRO、API Manifest 与版本化文件、Gitee 镜像 Manifest/签名；官方商店单独显示 current/PENDING，默认不阻塞自有渠道。不访问指南站 | 每次更新 API 发布源或 Gitee 镜像后运行；`--require-store` 用于要求官方商店也已更新 |
| `tools/publish-static-release.py` | 把当前发布物逐字节同步到 SH1 的 `/var/www/lextuo.com/acnh/releases/`:先执行完整发布自检,再上传 Agent 三件套、版本化 Manager NRO、两份清单签名,最后原子替换稳定 Manifest;拒绝覆盖哈希不同的版本化文件,上传后回读全部文件、缓存头、MIME、Range 和目录禁列 | 建立或更新 `api.lextuo.com` 静态发布镜像时;默认只打印计划,加 `--apply` 才连接 `sh1`,不会切换客户端 URL、提交或推送 |
| `tools/make-qr.py` | 把《森友物码册》小程序码(`src/acnh-chat-code-miniapp/resources/小程序码.jpg`)采样成模块矩阵,写进 `data/qr_miniapp.bin`(u16 宽高 + 每行位打包),供 App 的“聊天码说明”页用矩形逐格画出;同时输出 `build/scratch/qr-check.png` 便于肉眼复核。需要带 Pillow+numpy 的运行时 | 小程序码更新后(或改采样规则后);换码后请用手机扫一次真机截图确认可扫 |
| `tools/make-store-package.py` | 生成官方商店 `pkgbuild.json`、图标/横幅与本地测试仓库(`repo.json` + zip)。产物按**上游 spinarak 的格式**写(manifest 行 `U: <相对路径>`、`info.json` 九字段、`repo.json` 含 md5/sha256/binary/screens 等),可用上游构建器逐项比对(流程见 `docs/store-listing.md`) | 打包上架材料或验证商店流程时 |
| `tools/device-tests.py` | 真机回归测试两组(判定页面用**页面自身特征**:首页当前焦点行、说明页左下的二维码块、确认/结果页的大按钮,因此页眉入口改名或换语言都不会误判)。**故障注入**:`t1a/t1b`(可清理 / 清不掉的 `.acnh-tmp` 残留)、`t2`(记录写不进去)、`restore`(清注入并重装),`all` 连跑;断言"要么全落位、要么卡片逐字节不变",用 `log.txt` 的 `collect:`/`cleanup:` 行 + 卡上逐文件哈希。**启停循环**:`cycles [--cycles N]` 连续"相册 → 应用 → 退出",每轮都要求日志有首帧与干净退出的两行(守相册黑屏那个回归)。截图落在 `build/scratch/device-tests/` | 改过 `source/install/engine.cpp` 的写盘/回滚逻辑、或改动退出路径(`__nx_applet_exit_mode` / 显示层)之后 |
| `tools/ui-measure.py` | 像素尺子:`bbox`(窗口内墨迹外框与左右内缩)、`lines`(按文本行分段,每行的内缩/高度/宽度)、`runs`(某一行的墨迹段,看左边缘与居中)、`color`(某颜色的外框/中心/像素数)。背景可用 `--bg page\|card\|header\|border` 指名(与 `source/ui/app.cpp` 的调色板一致) | 改过任何排版(间距、居中、内缩)之后;把"看着有点歪"变成数字 |
| `tools/ncz-probe.sh` | 在开发机上用**应用自己的解码代码**跑压缩包(NSZ/XCZ):链 `container.* / ncz.* / ncz_decode.* / util/sha256.*`(主机 C++,不需要 Docker 与真机;zstd 用 brew 的),列出容器里的内容、打印块表(块大小 / 块数 / 声明解压总量),整份解码后打印字节数与 sha256。`<容器> [条目序号]`,不给序号时取最大的那个 `.ncz`(通常是本体) | 怀疑"某个压缩包解不开 / 装完起不来"时,先在开发机上判定:它报错即代码问题,它成功而真机失败则问题在别处(占位、记录、目标存储) |
| `tools/ncz-blocks.py` | 同一个问题的**独立**答案:自带 PFS0 与 HFS0(含 `secure` 分区)解析,按块表逐块解(zstd 命令行为主、python-zstandard 有则用),打印块表、每个块的"压缩 / 原样"、解码字节数与 sha256。与 `ncz-probe.sh` 对同一文件给出相同两个数字,才说明解码规则可信;不一致则指向读者而不是文件。`--entry` 选内容、`--limit N` 只看前几块(秒级) | `ncz-probe.sh` 报了错或改了任何解码逻辑之后;这也是"先在开发机上证明再上真机"的那份对照答案 |
| `tools/serve-package.py` | 给安装器的**下载来源**做对端的极简 HTTP 服务,四种模式:默认按契约发(`Range` → 206 + `Content-Range`;**`/` 也发这个文件**,所以在主机软键盘上要敲的地址只有数字、点和冒号)、`--no-range`(永远 200 + 整份文件,模拟不支持断点续传的服务端,T37)、`--status 404`(T38)、`--redirect <url>`(一律 302,**不需要文件参数** —— 让一段短地址跳到本来敲不动的长地址,例如自己的 https 服务器)。启动时打印"在主机上敲这个"的地址,每个请求按状态码与区间写日志(便于和主机屏上的结果对照)。纯标准库 | 真机验收下载来源时(主机当 client,开发机或自己的服务器当服务端);也可用来复核"地址不支持 Range 就该被拒绝"这条硬门 |

主机侧测试不在 `tools/` 下,单独放在 `tests/`:`make -C tests` 编译并运行清单解析、门控判定、
安装决策与 `state.json` 往返的单元测试(不需要 Docker 与真机)。

构建产物与日志等过程性材料放 `build/scratch/`(已忽略);真机验收结论写入 `docs/device-acceptance.md`。

## 本机联调更新中心

开发构建(`./tools/build.sh`,带 `+devaids`)会读取卡上的
`/switch/ACNH-Manager/dev-update-url`;release 构建忽略这个文件。App 的 HTTP 层只接受 HTTPS,
但 Switch 端不校验证书,所以本机自签 HTTPS 足够。清单仍必须同时用两把项目签名私钥签署。
`tools/build.sh` 也接受 `APP_VERSION=<版本>`;它会清理编译对象再构建,但保留
`build/scratch/` 下的日志、截图和本机测试素材。

下面的流程在本机发布一个较新的测试 NRO,再部署较低版本 QA 构建,让后者走完整的 Manager
自更新。示例使用新版本 `2.4.6`、旧版本 `2.4.5`:

```bash
QA_OLD=2.4.5
QA_NEW=2.4.6

# 1. 先构建一份只用于本机测试的更高版本 NRO
APP_VERSION="${QA_NEW}" ./tools/build.sh
mkdir -p build/scratch/update-test
cp acnh-manager.nro build/scratch/update-test/acnh-manager-"${QA_NEW}".nro

# 2. 生成本地清单和签名(使用 Gitee/API 共用的正式清单镜像)
cp packaging/static/agent-manifest.json build/scratch/update-test/agent-manifest.json
MAC_IP="$(ipconfig getifaddr en0)"
python3 tools/update-manager-manifest.py \
  --manifest build/scratch/update-test/agent-manifest.json \
  --nro build/scratch/update-test/acnh-manager-"${QA_NEW}".nro \
  --version "${QA_NEW}" \
  --url "https://${MAC_IP}:9443/acnh-manager-${QA_NEW}.nro"
python3 tools/sign-manifest.py \
  --manifest build/scratch/update-test/agent-manifest.json \
  --signature build/scratch/update-test/agent-manifest.json.sig \
  --ed25519-signature build/scratch/update-test/agent-manifest.json.ed25519.sig

# 3. 自签证书并启动 HTTPS 服务(单独占一个终端)
mkdir -p build/scratch/update-test-tls
openssl req -x509 -newkey rsa:2048 -nodes -days 1 \
  -keyout build/scratch/update-test-tls/key.pem \
  -out build/scratch/update-test-tls/cert.pem \
  -subj "/CN=${MAC_IP}" -addext "subjectAltName=IP:${MAC_IP}"
cd build/scratch/update-test
python3 - <<'PY'
import http.server
import ssl
server = http.server.ThreadingHTTPServer(("0.0.0.0", 9443),
                                         http.server.SimpleHTTPRequestHandler)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain("../update-test-tls/cert.pem", "../update-test-tls/key.pem")
server.socket = context.wrap_socket(server.socket, server_side=True)
server.serve_forever()
PY
```

回到仓库根,构建并部署较低的 QA 版本,再写入本机清单地址:

```bash
QA_OLD=2.4.5
APP_VERSION="${QA_OLD}" ./tools/build.sh
python3 tools/deploy-nro.py
printf 'https://%s:9443/agent-manifest.json\n' "$(ipconfig getifaddr en0)" \
  > build/scratch/dev-update-url
python3 tools/deploy-nro.py \
  --push-file build/scratch/dev-update-url --remote dev-update-url
```

打开 App → 首页「检查更新」→ 更新中心。Manager 条目应显示可更新到目标版本;按 `A`
下载并替换标准 NRO。从 HOME 快捷方式启动时,完成后底部出现「Ⓐ 立即重启本程序」,再按 `A`
应自动回到新版本。从相册/hbl 启动时,完成后底部出现「Ⓐ 退出后，从相册打开新版吧」,按 `A` 正常结束 applet;
再从相册打开,应运行刚安装的版本。两种启动路径都要分别验证,相册路径不得出现“立即重启”。

测试结束时停止 HTTPS 服务,把空的 `dev-update-url` 推到卡上,再重建并部署 Makefile
当前默认版本:

```bash
: > build/scratch/dev-update-url
python3 tools/deploy-nro.py --push-file build/scratch/dev-update-url --remote dev-update-url
./tools/build.sh
python3 tools/deploy-nro.py
```

## upload-client.py — 扮演安装页面的上传客户端

`tools/upload-client.py <包> [--host switch] [--port 4321] [--verbose] [--task <id>]`

主机把真正的安装页面发给浏览器;这个脚本做的是**页面 JS 要做的同一组调用**,所以上传那条路可以不用手机
就测通、也能看清单个片段去哪了:

    POST /upload/begin {name,size} -> taskId
    GET  /upload/next?taskId=…     -> 现在要哪一段(offset + size)
    POST /upload/part?taskId=…&offset=…  -> 原样发那一段

主机显示确认页时按 `A` 开始安装,脚本会一直供片段到主机报告 `done`/`failed`。`--task <id>` 用来接上一个
**已经在进行**的任务(页面刷新后就是这么接着喂的,id 在 `/status.json` 里)—— 调试中断/续传时很有用。
标准库实现;主机没开安装页时它会直接报"主机没有回答",而不是一直重试。

## build-villager-templates.py — 生成内嵌居民模板包

`python3 tools/build-villager-templates.py --nhse ../NHSE --output data/villager_templates.bin`
从 NHSE 的 417 对动物/房屋记录生成压缩模板包；任一编号缺失、成对目录不一致或
记录大小变化都会失败。仅在更新固定 NHSE 模板来源时运行，生成结果随 Manager 构建。
