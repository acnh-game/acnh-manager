# 发布流程

目标:把一个**已验证的** acnh-agent 构建与安装器一起发布到官方 Homebrew App Store，
并保持 API/Gitee 发布面、版本化 NRO、商店包与内嵌 payload 一致。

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
| 6 | 写不可变的 `packaging/nro/acnh-manager-<APP_VERSION>.nro`,并生成同一份当前版本 Manifest | Gitee 与 API 使用逐字节相同的清单，含当前 Agent；`baseUrl` 和 `manager.url` 都指向 API |
| 7 | **双签并镜像 Manifest**(`tools/sign-manifest.py`) | 对根 Manifest 同时生成旧 P-256 `.sig` 和 Ed25519 `.ed25519.sig`，再把清单与两份签名原样复制到 `packaging/static/` |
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
API/Gitee 两份清单、分别双签并执行完整发布自检。

新 Manager 的安装边界只看“是不是我们签名的包、文件是否完整、是否声明支持当前游戏”。
Agent 版本、协议、ABI、dirty 和 build flags 只作为发布元数据，不再是安装兼容门槛。
已经发布的老 Manager 仍然硬编码认识 `buildFlags=2`，所以 Gitee/API 共用的 Manifest 保留这层
兼容视图。接口中的 Agent 与文件哈希仍来自当前正式 Agent 记录。

Manager 2.4.6 直接内嵌 Agent 1.15.8。旧 Manager 从 Gitee 看到同一份最新 Manifest 后，
按其中的 API URL 下载 Agent/Manager；2.4.6 启动后直接读取 API Manifest。以后每次发布仍同时更新
Gitee 和 API，Gitee 只是旧 Manager 的发现入口，不会形成第二套版本事实。

`--manager-only` 不重建 forwarder,并在构建前用 `jq` 强制检查
`forwarder_nsp_meta.displayVersion == APP_VERSION`;发布自检还会再次检查。forwarder 必须在
前一提交里,否则 Manager NRO 的构建戳会带 `-dirty`,自检通过也不能作为正式发布件。这套流程适用于
agent 仓库已有开发提交、但这些提交尚未形成新的正式发布的情况。

`--allow-dirty` 是开发期开关(例如只想验证链本身能否跑通):它只把"本仓库干净"这一条降级成警告,
打出的 NRO 构建戳会带 `-dirty` —— 看到那个标志就说明这份产物不是发布件。

链条跑完还有三件**人工**动作(工具不替你推任何东西,也不会自动改远端):

1. 提交这一轮的产物:内嵌清单/payload、forwarder 的 `data/forwarder_nsp.bin` 与
   `data/forwarder_nsp_meta.bin`、`packaging/agent/<版本>/`、`packaging/agent-lock.json`、
   `packaging/nro/acnh-manager-<版本>.nro`、
   Gitee/API 共用的 `agent-manifest.json` 与两份根签名、
   `packaging/static/agent-manifest.json` 与两份 API 签名;
2. 分支与 tag 都要同时推到两个远端:

   ```bash
   git push origin main && git push github main
   git tag v<版本>
   git push origin v<版本> && git push github v<版本>
   ```
3. 可选:`gitee release create --tag v<版本> -n "ACNH-Manager <版本>" -b "<说明 + raw 下载地址>"`
   建一个给人看的发行版页面。
Manager/Agent 发布链**不操作指南站**：不修改、不构建、不提交、不部署，也不把指南站点
纳入发布检查。指南站是独立消费者，自己直接读取 API 的签名 Manifest 和 `manager.url`；
只有页面代码或内容本身变化时才由指南仓库独立构建、提交和部署。

**没 push 就等于没发布**:旧版 Manager 仍从 Gitee 读取清单，2.4.6 及之后读取 API。
Gitee 清单、API 清单或任一签名留在本地时，相应客户端会把更新入口当作不可用。

Gitee push 仍不等于全渠道发布完成。API 上传并回读通过后必须运行：

```bash
python3 tools/check-distribution.py
```

它只核对 Manager/Agent 自有渠道：本地版本化 NRO、API Manifest、Gitee 镜像及
`switch.cdn.fortheusers.org` 商店版本，不访问指南站。官方商店版本单独打印为 current/PENDING；只有显式传入
`--require-store` 才把商店落后视为失败。只有本命令对自有渠道返回成功后，才能报告
”全渠道发布完成“。`tools/release.sh` 本身只负责构建、API 静态目录和 Gitee 输入，结束时不会再声称整次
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

2.4.6 的发布锁与内嵌 payload 为 `acnh-agent 1.15.8`
(commit `aab5b09dc14b`, tag `release-1.15.8`, release `buildFlags=262`)。Manager 自身改用
`api.lextuo.com`；Gitee 与 API 继续共同发布当前 Agent/Manager Manifest。

2.4.7 的发布锁与内嵌 payload 为 `acnh-agent 1.15.11`
(commit `8f49e87bc2a4`, tag `release-1.15.11`, release `buildFlags=262`)。这一版同时修复
Agent 1.15.10 读取 1.15.9 schema 3 配对数据时的兼容问题，并把内嵌清单的 Agent `baseUrl`
统一到 API 版本化路径。

2.5.0 的发布锁与内嵌 payload 为 `acnh-agent 1.17.0`
(commit `3d26279a5674`, tag `release-1.17.0`, release `buildFlags=262`)。这一版把受控相册
删除、`caps:a` 权限、MyDesign 计划槽位幂等重试与 1.16.2 的实态相册刷新一起交付，并同步
更新 Manager 的功能说明页、已安装/运行中构建判定和 2.5.0 forwarder。

### 2.1 后续只发布 Agent 通道

后续发布新 Agent 时，先完成 Agent 正式发布和导入门控，再用
`import-agent-release.py --remote-only` 生成当前远端清单，双签后同时更新 Gitee 与 API。
已安装的当前 Manager 能直接安装经过验签的新 Agent，不需要为了每个 Agent 补丁同步发布新
Manager NRO。标准顺序如下：

1. 在 `acnh-agent` 完成正式 release 构建，留下
   `dist/acnh-3.0.3-verified/` 与对应 `release-<版本>` tag；
2. 用该 tag 中的 `make-minimal-npdm.py` 从原始 `main.npdm` 派生发布用 NPDM；
3. 运行 `import-agent-release.py --remote-only`，写入
   `packaging/agent/<新版本>/` 并更新根 `agent-manifest.json`，同时保留当前 `manager`
   自更新对象；
4. 运行 `sign-manifest.py` 双签根 Manifest；
5. 把根 Manifest 和两份签名逐字节复制到 `packaging/static/`；
6. 运行 `verify-release.py --nro packaging/nro/acnh-manager-<APP_VERSION>.nro`；它应同时证明
   当前 Manager/NRO 仍绑定旧的 `agent-lock.json`，而远端 Manifest 绑定新的已签名 Agent；
7. 运行 `publish-static-release.py --apply` 上传 API 并完成公网回读；
8. 提交新发布记录、根 Manifest、API 镜像 Manifest 与签名，并双远端推送；
9. 运行 `check-distribution.py`。

这条路径**不修改** `APP_VERSION`、`packaging/agent-lock.json`、`data/`、现有
`packaging/nro/acnh-manager-<APP_VERSION>.nro`，也不操作指南仓库。新安装或离线回退仍使用
Manager NRO 内嵌的旧 Agent；联网更新中心会看到新 Agent 并执行正常的下载、逐文件校验与安装。
旧入口 `publish-agent-channel.sh` 保持停用，因为它既不上传 API，也不会同步
`packaging/static/`，不能完成当前双源发布。

维护提醒：Manager 2.4.6 的校验重构曾错误地要求远端 Manifest 的 Agent 版本必须等于
`agent-lock.json` 的版本，导致 `import-agent-release.py --remote-only` 成功后
`verify-release.py` 仍失败。两者必须分开约束：锁与 `data/`/NRO 绑定 Manager 内嵌
Agent，远端 Manifest 则绑定自己的不可变已签名 Agent 记录。Agent-only 发布必须保留
这条差异。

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

兼容字段不改变 NRO、NRO 哈希或商店 PR。只要仍需服务旧 Manager，Gitee/API 共用 Manifest
就必须保留这组覆盖。

## 3. 自检(第 8 步)

```bash
python3 tools/verify-release.py --nro acnh-manager.nro
```

核对四处一致:发布锁内部一致;`packaging/agent/<版本>/` 里三个 payload 的哈希与锁一致、
`acnh-agent.version`/`manifest.json` 的内容与锁一致;当前锁还必须验证 `release.json.sig`,
并核对锁里的 release tag、清单哈希、签名哈希、version 哈希与 `keyId`;`data/` 里的内嵌 trio
与发布记录逐字节相同;
Gitee/API 共用清单除 `manager` 对象、API `baseUrl` 与规定的旧兼容字段外，必须与当前发布记录
相同；`manager` 对象大小/哈希/版本必须匹配 `packaging/nro/` 里的 NRO；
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
   官方商店 `pkgbuild.json` 的 `info.url` 使用公开 GitHub 仓库主页；
   **下载不走 Gitee 发行版资产**；`pkgbuild.json` 的 update 资产指向 GitHub 仓库中与 PR
   版本相同的不可变 NRO：
   `https://github.com/acnh-game/acnh-manager/raw/refs/heads/main/packaging/nro/acnh-manager-<版本>.nro`。
   官方商店 PR 的标题、正文与评论不提及运行时私有发布域名；
2. 每个新 Manager 版本都从最新 `upstream/main` 建立新 PR:
   新增 `packages/acnh-manager/{pkgbuild.json,icon.png,screen.png}`。如果上一版 Manager PR
   仍未合并，必须关闭旧 PR、删除旧分支并新建替代 PR；禁止继续修改旧 PR;
3. PR 阶段 CI 会构建出一个预览仓库并评论在 PR 里,先按评论自查;
4. 合并到 main 后 CI(spinarak)重建并部署到 `switch.cdn.fortheusers.org`,当天生效;
   客户端受 repo.json 缓存影响,可能需要等一会儿或重新打开商店。

官方商店对"写入 `/atmosphere/contents/<tid>/` 的包"已有先例(`UltimateTrainingModpack`、`SwitchCast`),
但审核有裁量权;被拒或排队期间,**API 的直链兜底**必须可用(见第 6 节)。

当前发布状态:1.0.1 的初始收录 PR #852 与 2.2.1 的升级 PR
[#975](https://github.com/fortheusers/switch-hbas-repo/pull/975) 已合并;2.4.7 的
[#1166](https://github.com/fortheusers/switch-hbas-repo/pull/1166) 已合并。2.5.0 由新 PR
[#1219](https://github.com/fortheusers/switch-hbas-repo/pull/1219) 提交，`deploy` CI 与
Manifest 布局检查已通过，等待商店维护者审核；旧 2.4.6 PR #1163、更早的
#1080/#1161/#1162 保持关闭。

## 6. 托管与直链(API 正式源 + Gitee 镜像)

2.4.6 起正式发布根是：

```text
https://api.lextuo.com/acnh/releases/
```

正式 API 路径：

```text
agent-manifest.json
agent-manifest.json.sig
agent-manifest.json.ed25519.sig
agent/<agentVersion>/{subsdk9,main.npdm,acnh-agent.version}
manager/acnh-manager-<appVersion>.nro
```

Gitee 仓库根目录只保留：

```text
agent-manifest.json
agent-manifest.json.sig
agent-manifest.json.ed25519.sig
```

每次发布都会把同一份 Manifest 和同样的两份签名同时发布到 Gitee 与 API。Gitee Manifest
使用当前 Agent 和当前 Manager，但其中的 `baseUrl` 与 `manager.url` 都指向 API。因此旧 Manager
仍通过 Gitee 发现新版本，实际 payload 从 API 下载；2.4.6 及之后不经过 Gitee。

清单与签名要求：

- 根目录 `agent-manifest.json` 与 `packaging/static/agent-manifest.json` 必须逐字节相同，
  Agent 与 Manager 都是当前发布版本；
- 两份清单都携带同一个 `manager` 对象，版本为当前 `APP_VERSION`，URL 指向 API 上不可变的
  `acnh-manager-<appVersion>.nro`；
- 根清单同时有 P-256 `.sig` 和 Ed25519 `.ed25519.sig`，并把这两个签名原样复制到
  `packaging/static/`。签名输入与密钥规则见 `docs/architecture.md` 第 9.2 节；
- 仓库里 `packaging/agent/<版本>/manifest.json` 是不可变发布记录。重新导入同一记录时不得改写
  它的原始 `baseUrl`；API/Gitee 地址差异只存在于两份对外 Manifest。

发布与上线顺序：

1. 构建 NRO，运行 `build-release-manifests.py` 生成逐字节相同的 Gitee/API Manifest；
2. 双签清单并把签名复制到 API 静态目录；
3. 运行 `verify-release.py --nro acnh-manager.nro`；
4. 先运行 `publish-static-release.py --apply` 上传 API 版本化文件和正式清单；
5. 公网回读 API 全部通过后，再提交并推送 Gitee Manifest、签名与 Manager 版本化文件；
6. 运行 `check-distribution.py`。

顺序不能反转。旧 Manager 会立即读取 Gitee 桥，如果 API 上还没有对应的 2.4.6 NRO，
迁移会失败。

### 6.1 SH1 静态发布镜像

SH1 已把下面的稳定前缀映射到 `/var/www/lextuo.com/acnh/releases/`:

```text
https://api.lextuo.com/acnh/releases/
```

把当前已验证发布物同步到镜像:

```bash
python3 tools/publish-static-release.py           # 本地自检并打印计划
python3 tools/publish-static-release.py --apply   # 通过 SSH 写入 sh1 并做公网回读
```

工具上传当前 Manifest 引用的 Agent 文件、当前 `APP_VERSION` 对应的版本化 NRO、
API 清单两份签名和 API 稳定 Manifest。顺序固定为
版本化文件 → 签名 → Manifest;任何版本化目标
已经存在但哈希不同都会拒绝覆盖。上传后逐字节回读全部文件,并验证 MIME、稳定入口的
`max-age=60, must-revalidate`、版本化路径的年度 `immutable`、Range 与目录禁列。

该步骤只更新 API 正式源，不修改 Gitee。Gitee 根 Manifest 与签名仍由 Git 提交和推送更新，
内容保持与 API 逐字节一致。

## 7. 版本与记录

- 本仓库版本(`APP_VERSION`)与商店条目 `version` 必须一致;功能更新升 Minor、修复升 Patch、
  特大变更先问用户(工作区规则);
- 每次发布后把结论写进 `docs/device-acceptance.md`:安装了哪个 agent 版本、在什么构建上验过、
  失败用例的观察结果。

## 8. 尚未完成的部分(明确记录)

- **发布端的连通性**:托管方的可达性会变(历史上换过一次,当时那家在作者网络上整条链路超时),
  所以每次换托管方或发版都要先核对 raw 地址能匿名取到东西,再谈 App 侧;App 侧对失败的处理是
  如实报错并静默退回内置版本,真机是否稳定以 `docs/device-acceptance.md` 的验收记录为准;
- **商店收录**:2.5.0 的商店 PR #1219 已通过 CI，等待维护者合并；2.4.7 的 PR #1166
  已合并。1.0.1 的初始收录 PR #852 与 2.2.1 的升级 PR #975 已合并。这里记录的是发布动作状态，
  不是代码功能缺口。
