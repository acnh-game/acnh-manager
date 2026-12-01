# 发布流程

目标:把一个**已验证的** acnh-agent 构建与安装器一起发布到官方 Homebrew App Store,并保持
指南站、商店包、NRO 内嵌 payload 三处版本一致。

## 1. 一条命令跑完整条链

```bash
./tools/release.sh                  # 全流程(docker 需要提权)
./tools/release.sh --skip-agent-build --skip-store
./tools/release.sh --allow-dirty    # 只用于开发期验证链本身,不构成发布
```

链条(全部在本仓库内执行,acnh-agent 只以**只读**方式参与):

| 步 | 做什么 | 关键约束 |
|---|---|---|
| 0 | 前置检查 | **两个仓库都必须干净**;agent `HEAD` 必须恰好有一个 `release-<major>.<minor>.<patch>` tag;原始 NPDM 在;docker 在 |
| 1 | 固定镜像里执行 acnh-agent 的 `make release` | agent 仓库 `:ro` 挂载,容器里先拷到 `/work` 再构建和签名 —— **它的 `dist/` 不会被读写**;发布私钥只在临时容器内以 `0600` 短暂复制 |
| 1b | 校验暂存产物来自当前 agent HEAD | 挡住"`--skip-agent-build` 时拿旧产物配新 HEAD 发布":产物自带 `version.json.commit` 与 `commit.txt` 都必须等于 HEAD |
| 2 | 用 acnh-agent 的 `make-minimal-npdm.py` 从原始 NPDM 派生 `main.npdm` | 原始 NPDM 来自 agent 的 `research/`(只读),产物写进本仓库 `build/scratch/` |
| 3 | 发布门控 + 导入 | 验证 Agent `release.json.sig`,并交叉核对版本、协议、ABI、构建标志、NSO 哈希、游戏 profile/title/build;见第 2 节 |
| 4 | 用固定容器从 hbl 源码编译 loader 并生成 forwarder NSP | 仓库不保存编译后的 loader 二进制;源码与产物哈希进入 provenance |
| 5 | 构建 NRO(`data/` 经 bin2s 进 `.rodata`) | 与普通构建同一条命令 |
| 6 | 写不可变的 `packaging/nro/acnh-manager-<APP_VERSION>.nro`,并把版本/大小/SHA-256 与该版本 URL 写入根清单 `manager` 对象 | 文件是审计归档、Manager 自更新目标和商店 PR 的 update 来源;同名文件不得被后续版本覆盖 |
| 7 | **给根目录的 `agent-manifest.json` 双签**(`tools/sign-manifest.py`) | 同时生成旧 P-256 `.sig` 和 Ed25519 `.ed25519.sig`;漏任一份 = 一类客户端把清单当垃圾丢掉。P-256 路径用 `--key` / `ACNH_MANAGER_SIGNING_KEY`,Ed25519 路径用 `--ed25519-key` / `ACNH_SIGNING_KEY`,缺任一把都直接拒绝 |
| 8 | 自检 `tools/verify-release.py` | 见第 3 节;自检同时验签,抓"清单改了没重签" |
| 9 | 打商店包 | `tools/make-store-package.py` |

前置:acnh-agent 工作树干净且 HEAD 有正式 release tag、`research/` 里有原始 `main.npdm`、docker 可用、**两把发布签名私钥
都在**(旧 `~/.switch/acnh-manager-signing-key.pem` 与新
`~/.switch/acnh-signing-key.pem`,均位于 `~/.switch/`,权限 600);改完代码后先跑
`make -C tests`。

只更新 Manager、继续沿用已锁定的 agent 发布时使用两阶段流程:

```bash
./tools/release.sh --prepare-forwarder
git add data/forwarder_nsp.bin data/forwarder_nsp_meta.bin
git commit -m "release: prepare forwarder for <版本>"
./tools/release.sh --manager-only
```

第一阶段按当前 `APP_VERSION` 重建 forwarder 并立即提交。第二阶段从干净树读取
`packaging/agent-lock.json` 中的现有 agent 版本,不要求 agent 当前 HEAD、工作树状态或原始 NPDM
与发布锁一致,不重跑 agent 构建,也不导入 agent payload;它只构建 Manager NRO、刷新根清单的
`manager` 对象、双签并执行完整发布自检。

新 Manager 的安装边界只看“是不是我们签名的包、文件是否完整、是否声明支持当前游戏”。
Agent 版本、协议、ABI、dirty 和 build flags 只作为发布元数据，不再是安装兼容门槛。
已经发布的老 Manager 二进制仍然硬编码认识 `buildFlags=2`，因此第一次迁移仍需先让它升级；
这是旧客户端的兼容限制，不是新 Manager 要继续继承的规则。

因此**第一个过渡发布必须走 `--manager-only`**,保留 legacy agent lock,让旧 Manager 仍能验签、
读取 `manager` 自更新对象并升级。新 Manager 铺开后才运行完整的 Agent 发布链。不能把新 Manager
与硬化 Agent 塞进同一个第一次发布，否则旧 Manager 会因不认识新 Agent 的 build flags 而拒绝
整份清单，连 Manager 自更新入口都看不到。

`--manager-only` 不重建 forwarder,并在构建前用 `jq` 强制检查
`forwarder_nsp_meta.displayVersion == APP_VERSION`;发布自检还会再次检查。forwarder 必须在
前一提交里,否则 Manager NRO 的构建戳会带 `-dirty`,自检通过也不能作为正式发布件。这套流程适用于
agent 仓库已有开发提交、但这些提交尚未形成新的正式发布的情况。

`--allow-dirty` 是开发期开关(例如只想验证链本身能否跑通):它只把"本仓库干净"这一条降级成警告,
打出的 NRO 构建戳会带 `-dirty` —— 看到那个标志就说明这份产物不是发布件。

链条跑完还有四件**人工**动作(工具不替你推任何东西,也不会自动改远端):

1. 提交这一轮的产物:内嵌清单/payload、forwarder 的 `data/forwarder_nsp.bin` 与
   `data/forwarder_nsp_meta.bin`、`packaging/agent/<版本>/`、`packaging/agent-lock.json`、
   `packaging/nro/acnh-manager-<版本>.nro`、
   带 `manager` 对象的 `agent-manifest.json`、
   `agent-manifest.json.sig` 与 `agent-manifest.json.ed25519.sig`;
2. 分支与 tag 都要同时推到两个远端:

   ```bash
   git push origin main && git push github main
   git tag v<版本>
   git push origin v<版本> && git push github v<版本>
   ```
3. 可选:`gitee release create --tag v<版本> -n "ACNH-Manager <版本>" -b "<说明 + raw 下载地址>"`
   建一个给人看的发行版页面。
4. **同步指南页兜底**(另一个仓库,单独提交、单独部署):

   ```bash
   python3 tools/sync-guide-fallback.py --dry-run   # 先看会改哪些文件
   python3 tools/sync-guide-fallback.py            # 默认写到 ../acnh-chat-code-guide/public/
   ```

   它按 **SD 卡同款目录结构**写入指南页自己的副本 ——
   `switch/ACNH-Manager/acnh-manager.nro`(与卡上同名,玩家下载后不用改名)与
   `atmosphere/contents/01006F8002326000/exefs/{subsdk9,main.npdm,acnh-agent.version}` —— 并刷新页面
   运行时读的 `agent-files.json`(版本 / 大小 / sha256 / 路径)。每个文件在写入前都用发布锁与发布记录的
   哈希核对过,所以"指南页发什么"和"App 装什么"不会悄悄分叉。**工具不碰 git**:在指南页仓库里自己
   提交,再按它的 README 部署 `dist/`。

**没 push 就等于没发布**:App 读的是 Gitee raw 上已推送的内容,清单与签名留在本地时线上表现为
"检查失败: 清单签名校验失败 / 清单不可用"。

Gitee push 仍不等于全渠道发布完成。指南站部署到 `sh1` 后必须运行：

```bash
python3 tools/check-distribution.py
```

它核对本地版本化 NRO、Gitee 同版本 NRO 与 Manager 清单、SH1 指南站 NRO 和
`agent-files.json`。官方商店版本单独打印为 current/PENDING；只有显式传入
`--require-store` 才把商店落后视为失败。只有本命令对自有渠道返回成功后，才能报告
”全渠道发布完成“。`tools/release.sh` 本身只负责构建和 Gitee 资产，结束时不会再声称整次
发布已经完成。

## 2. 门控与导入(第 3 步的细节)

```bash
python3 tools/import-agent-release.py --dry-run \
    --nso <构建产物>/acnh-agent.nso --npdm <派生目录>/main.npdm \
    --version-json <构建产物>/version.json \
    --release-json <发布包>/release.json \
    --release-signature <发布包>/release.json.sig \
    --original-npdm <原始 main.npdm>
```

`--nso` / `--npdm` / `--version-json` / `--release-json` / `--release-signature` **都是必填**:
发布必须来自刚构建出来的产物,不接受 `acnh-agent/dist/` 里的现成文件(手工跑时也得自己给路径)。

门控(任一不过即拒绝,退出码 2):`release.json.sig` 用固定领域
`ACNH-AGENT-RELEASE-v1` 和 Manager 已内嵌的 Ed25519 公钥验签成功；签名清单中的
`nsoSha256`、`versionSha256` 分别等于实际 NSO 和版本侧车；签名清单声明支持当前
title/build；`profiles.json` 与命令行指纹一致；**派生 NPDM 重放校验**成功。
Agent 的版本号、协议、ABI、dirty 和 build flags 不参与这项判定。落盘内容:

```
packaging/agent-lock.json          发布锁(版本/commit/文件哈希/构建指纹/P-256 与 Ed25519
                                   公钥指纹,以及 Agent release tag/清单哈希/签名哈希/
                                   version 哈希/keyId)
packaging/agent/<agentVersion>/    发布记录,保留原始文件名:
                                     subsdk9 / main.npdm / acnh-agent.version / manifest.json /
                                     release.json / release.json.sig
data/manifest.bin                  内嵌发布清单(json 文本)
data/subsdk9.bin                   内嵌 payload 文件(清单里 source=subsdk9)
data/main_npdm.bin                 内嵌 payload 文件(source=main.npdm)
data/acnh_agent_version.bin        内嵌 payload 文件(source=acnh-agent.version)
agent-manifest.json                仓库根目录的"当前版本"清单(agent/game 字段来自
                                     发布记录,另带 Manager 自更新对象;更新中心按 raw
                                     地址读它)
agent-manifest.json.sig            旧 P-256 签名(供已发布 Manager 升级)
agent-manifest.json.ed25519.sig    Ed25519 签名(当前客户端强制验证)
```

发布记录与 `data/` 由同一次导入写出,内容逐字节对应;`data/` 只是改名后的构建输入。
`data/` 是 devkitPro 的 DATA 目录:构建时 bin2s 把每个文件变成 `.rodata` 里的符号
(`subsdk9.bin` → `subsdk9_bin` / `subsdk9_bin_size`),由 `source/payload/embedded.cpp` 读取,
所以正式通道不需要 romfs / devoptab / 任何服务。**DATA 目录里的文件必须带 `.bin` 后缀**
(构建规则是 `%.bin.o: %.bin`),文件名里的点会变成下划线。

2.4.3 的发布锁与内嵌 payload 统一为 `acnh-agent 1.15.2`
(commit `527398be5d6a`, tag `release-1.15.2`, release `buildFlags=262`)。新导入必须带签名
证据；Agent 自身是否属于正式构建由 Agent 发布审计保证，Manager 不再把锁里的版本或功能位
作为安装兼容门槛。此前 2.4.2 曾短暂处于“远端 1.15.2、内嵌 1.15.1”的双轨状态；2.4.3
将两者收口到同一版本。

2.4.5 的发布锁与内嵌 payload 为 `acnh-agent 1.15.4`
(commit `dafd394c90f1`, tag `release-1.15.4`, release `buildFlags=262`)。新安装、离线安装
与远端更新通道因此都提供 1.15.4。

### 2.1 只发布远端 Agent 更新通道

已安装的当前 Manager 能直接安装经过验签的新 Agent；不需要为了每个 Agent 补丁同步发布新
Manager NRO。只更新远端通道时使用：

```bash
./tools/publish-agent-channel.sh
```

该流程要求 Manager 与 Agent 工作树都干净，且 `dist/acnh-3.0.3-verified/` 的签名清单、
正式 release tag 与 tag 指向的完整 commit 三者一致；Agent main 可以在 tag 后有纯文档提交。
它派生 `main.npdm`，通过
`import-agent-release.py --remote-only` 写入 `packaging/agent/<新版本>/` 和根
`agent-manifest.json`，保留当前 `manager` 自更新对象及旧 Manager 需要的兼容字段，然后双签并
验证现有 NRO 内嵌的旧 Agent 仍与 `agent-lock.json`、`data/` 一致。

这条路径**不修改** `APP_VERSION`、`packaging/agent-lock.json`、`data/`、现有
`packaging/nro/acnh-manager-<APP_VERSION>.nro` 或指南页兜底 payload。新安装或离线回退仍使用
Manager NRO 内嵌的旧 Agent；联网更新中心会看到新 Agent 并执行正常的下载、逐文件校验与安装。
提交并双远端推送新发布记录、根清单和两份签名后，更新才真正上线。

### 2.2 旧 Manager 的清单兼容层

Manager 2.3.2 仍强制要求根清单的 `agent` 对象同时包含 `dirty` 和 `buildFlags`，
并且只接受旧发布标志 `buildFlags=2`。为了让这些已安装版本仍能看到 Manager 2.4.x
和 Agent 1.15.1 的升级入口，线上下载的根 `agent-manifest.json` 暂时增加：

```json
"dirty": false,
"buildFlags": 2
```

这组字段只存在于根清单，不写回 `packaging/agent/<版本>/manifest.json` 或
`data/manifest.bin`；真实发布记录继续保留 `buildFlags=262`。根清单仍由 P-256 和
Ed25519 双签，`verify-release.py` 只允许这一组明确的旧版兼容差异，其他任何与发布
记录的偏差仍会失败。

兼容字段不改变 NRO、NRO 哈希或商店 PR。等绝大部分用户升级到 Manager 2.4.x 后，
从根清单删除这两个字段并重新双签即可，不需要发布新 NRO。

## 3. 自检(第 8 步)

```bash
python3 tools/verify-release.py --nro acnh-manager.nro
```

核对四处一致:发布锁内部一致;`packaging/agent/<版本>/` 里三个 payload 的哈希与锁一致、
`acnh-agent.version`/`manifest.json` 的内容与锁一致;当前锁还必须验证 `release.json.sig`,
并核对锁里的 release tag、清单哈希、签名哈希、version 哈希与 `keyId`;`data/` 里的内嵌 trio
与发布记录逐字节相同;
根清单除可选的 `manager` 对象外必须与发布记录相同,且该对象的大小/哈希/版本必须匹配
`packaging/nro/` 里的 NRO;
forwarder 的 NSP 与 `SOURCE.json`/源码哈希一致,且仓库没有编译后的 loader 二进制;给了 `--nro`
时还要求 **NRO 里确实找得到内嵌清单、三个 payload 与 forwarder NSP 的原始字节**,并且 **NRO 的
构建戳对得上当前 `source/` + `data/` + `assets/`**(戳里的 `src:<8 hex>` 与现场重算值一致)。
这是唯一能抓住"手上这个 NRO 嵌的不是锁里那一份"的检查,可以单独挂到 CI。

第二条尤其重要:只查 payload 是抓不到"**源码改了但 NRO 没重建**"的(内嵌字节没变,自检照样全过)。
实测:往 `source/` 里放一个无关文件后,戳从 `src:445e4876` 变成 `src:bd493d78`,自检立刻报
`NRO 是当前源码树构建的` 失败。戳带 `-dirty` 时只提示不失败 —— 那是"构建时工作树不干净"的标记。

### 3.1 产物哈希的稳定性(实测)

同一提交、同一镜像、同一条命令构建两次 → 字节一致(可复现);**换拷贝方式也一致**:发布链用
`tar` 顺序与"反序逐个拷贝"两种方式构建,产物哈希相同。

这条性质来自 acnh-agent 侧的一处修复(2026-09-17):它的 `misc/mk/common.mk` 原先直接用
`find`/`$(wildcard ...)` 列源文件,而这两个返回的是**目录项顺序**,`OFILES` 顺序即链接顺序,
于是同一提交在不同文件系统下会链接出不同布局 —— 实测同一提交同一镜像:挂载构建 74 062 B
(`978a90b6…`)、拷贝构建 73 978 B(`1dd59c9b…`),两者目标文件集合(105)与符号集合(178)
完全相同,只有 67 个符号地址整体平移。修复后 `MODULES`/`SOURCES`/`CFILES`/`CPPFILES`/`SFILES`/
`BINFILES` 全部排序,`make audit` 会拦住未排序的 `wildcard`;细节见 acnh-agent 的
[`docs/versioning.md`](../../acnh-agent/docs/versioning.md) §4.1。

因此:**发布记录里的哈希可以在任何机器上重建比对**;只是要记得,任何一次源码改动(哪怕是注释)
都会换掉哈希,所以对账用的是"当前提交 + 发布锁",不是跨提交的绝对数值。

## 4. 打包商店材料(第 9 步)

```bash
./tools/build.sh                          # 产出 acnh-manager.nro
python3 tools/make-store-package.py       # 产出 build/scratch/store/
```

产物与用途:

| 路径 | 用途 |
|---|---|
| `packages/acnh-manager/pkgbuild.json` | 提交给官方数据仓库 `fortheusers/switch-hbas-repo` 的元数据；update 资产指向与条目版本相同的 `acnh-manager-<版本>.nro` |
| `packages/acnh-manager/icon.png`、`screen.png` | 商店图标与横幅 |
| `zips/acnh-manager.zip` | 包内容(`switch/ACNH-Manager/acnh-manager.nro` + `manifest.install` + `info.json`) |
| `repo.json` | **本地测试仓库**:与官方 CDN 同布局,可作为 Sphaira 自定义商店源验证"搜索→安装→更新→卸载" |

## 5. 上架官方商店

1. 项目托管在 Gitee `acnh-game/acnh-manager`(公开),GitHub 为同步镜像:打 tag `v<版本>` 后
   同时推到 `origin` 与 `github`,可选地用
   `gitee release create --tag v<版本> -n "ACNH-Manager <版本>" -b "<说明>"` 建一个给人看的发行版页面;
   **下载不走发行版资产**(Gitee CLI 传不了附件),`pkgbuild.json` 的 update 资产指向仓库里与
   该 PR 版本相同的 `packaging/nro/acnh-manager-<版本>.nro` raw 地址;
2. 向 `fortheusers/switch-hbas-repo` 提 PR:新增 `packages/acnh-manager/{pkgbuild.json,icon.png,screen.png}`;
3. PR 阶段 CI 会构建出一个预览仓库并评论在 PR 里,先按评论自查;
4. 合并到 main 后 CI(spinarak)重建并部署到 `switch.cdn.fortheusers.org`,当天生效;
   客户端受 repo.json 缓存影响,可能需要等一会儿或重新打开商店。

官方商店对"写入 `/atmosphere/contents/<tid>/` 的包"已有先例(`UltimateTrainingModpack`、`SwitchCast`),
但审核有裁量权;被拒或排队期间,**Gitee raw 的直链兜底**必须可用(见第 6 节)。

当前发布状态:1.0.1 的初始收录 PR #852 与 2.2.1 的升级 PR
[#975](https://github.com/fortheusers/switch-hbas-repo/pull/975) 已合并;升级 PR
[#1080](https://github.com/fortheusers/switch-hbas-repo/pull/1080) 已复用并更新为 2.4.2,
CI 通过,等待商店维护者合并。

## 6. 托管与直链(Gitee)

项目全部托管在 Gitee,不依赖自建服务器;**五类对外地址都是同一个 raw 前缀**:

```
# 前缀
https://gitee.com/acnh-game/acnh-manager/raw/main/

# agent 三件套(发布记录就提交在仓库里)
…/raw/main/packaging/agent/<agentVersion>/{subsdk9,main.npdm,acnh-agent.version}
# 更新检查读的"当前版本"清单:导入工具每次都会刷新仓库根目录这份
…/raw/main/agent-manifest.json
# 旧 P-256 清单签名(已发布 Manager 用它完成升级)
…/raw/main/agent-manifest.json.sig
# 当前客户端强制验证的 Ed25519 清单签名
…/raw/main/agent-manifest.json.ed25519.sig
# 当前版本清单里的 Manager 自更新目标，以及该版本商店 PR 的 update 资产
…/raw/main/packaging/nro/acnh-manager-<appVersion>.nro
```

raw 请求会 302 到 `raw.giteeusercontent.com` 的带签名地址(2026-09-20 实测:匿名可取的完整
跳转链,内容与仓库里逐字节一致;App 的 libcurl 开了跟随跳转,所以这一层对上层透明)。

要点:

- `packaging/agent/<agentVersion>/manifest.json` 是发布记录,**仓库根目录的 `agent-manifest.json`
  是它的副本**,由 `tools/import-agent-release.py` 在导入时一起写 —— App 的联网检查读后者的
  raw URL(见 `docs/architecture.md` 第 9 节),所以"最新版本"和"发布记录"永远同源;
- **清单必须双签后再推**:`python3 tools/sign-manifest.py --key
  ~/.switch/acnh-manager-signing-key.pem --ed25519-key ~/.switch/acnh-signing-key.pem`,
  然后把 `agent-manifest.json`、`agent-manifest.json.sig` 与
  `agent-manifest.json.ed25519.sig` 一起提交。旧 `.sig` 是已发布 Manager 的升级路径;
  `.ed25519.sig` 是过渡版的首选签名,签名输入为 `"ACNH-MANAGER-MANIFEST-v1" NUL ||`
  清单原始字节。工具会先核对两把私钥分别与 `data/agent_pubkey.bin`、
  `data/agent_ed25519_pubkey.bin` 配套,签完再用 OpenSSL 复验两份签名。
  私钥**不入库**;丢失或更换的后果见 `docs/architecture.md` 第 9.2 节。P-256 签名仍不是确定性的
  (openssl 每次用新的随机 k),相同清单重签可能得到不同 `.sig`;Ed25519 签名则固定为 64 字节。
- **发布锁记着两把签名公钥的指纹**(`signingPublicKeySha256` 与
  `ed25519SigningPublicKeySha256`):自检会分别与 `data/agent_pubkey.bin`、
  `data/agent_ed25519_pubkey.bin` 比对,所以任何换钥都会在发布 diff 里显式出现;
- 清单里的 `baseUrl` 指向 `packaging/agent/<agentVersion>/` 的 raw 前缀,`files[].source` 相对它解析;
- 玩家侧"一键更新"走的就是这两条:清单(带签名)+ `baseUrl` 下的三个文件,App 按清单里的
  size/sha256 逐个校验后才落盘;
- raw 端点只认**公开仓库 + 已推送的提交**:改完这两个文件必须提交并 push,线上地址才会更新
  (这是"忘了推"最常见的坑,验收时先核对 raw 地址能取到东西);
- Manager 自更新清单和商店 update 资产都取
  `packaging/nro/acnh-manager-<appVersion>.nro`。固定的 `agent-manifest.json` 是“最新版本索引”，
  它指向不可变的版本化 NRO；商店在构建时把 update 资产打进自己的包，因此每个商店 PR 必须引用
  与条目版本相同的文件 (`docs/store-listing.md` 上架清单有步骤);
- 人类看的发布页用 `gitee release create --tag v<appVersion> -n "ACNH-Manager <appVersion>"
  -b "<说明 + 上面的 raw 下载地址>"` 建(tag 先同时推到 `origin` 与 `github`);**Gitee CLI
  不能给发行版传附件**,所以下载永远走 raw 地址,发行版页面只是给人和搜索引擎看的入口。

## 7. 版本与记录

- 本仓库版本(`APP_VERSION`)与商店条目 `version` 必须一致;功能更新升 Minor、修复升 Patch、
  特大变更先问用户(工作区规则);
- 每次发布后把结论写进 `docs/device-acceptance.md`:安装了哪个 agent 版本、在什么构建上验过、
  失败用例的观察结果。

## 8. 尚未完成的部分(明确记录)

- **发布端的连通性**:托管方的可达性会变(历史上换过一次,当时那家在作者网络上整条链路超时),
  所以每次换托管方或发版都要先核对 raw 地址能匿名取到东西,再谈 App 侧;App 侧对失败的处理是
  如实报错并静默退回内置版本,真机是否稳定以 `docs/device-acceptance.md` 的验收记录为准;
- **商店收录**:PR #1080 已原地更新到 2.4.5，CI 通过，等待商店维护者合并；2.4.2 的历史更新
  已包含在同一个 PR 中。1.0.1 的初始收录 PR #852 与 2.2.1 的升级 PR #975 已合并。这里记录的是
  发布动作状态，不是代码功能缺口。
