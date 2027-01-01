# 发布流程

目标：把一个已经验证的 Game Agent 构建和 ACNH-Manager 安装器发布到自己的签名更新源与官方
Homebrew App Store，并保证源码 tag、API 清单、GitHub Release 附件和商店元数据描述同一个版本。

## 1. 发布面与唯一事实

Manager 有三个用途不同的发布面：

| 发布面 | 用途 | 谁读取 |
|---|---|---|
| GitHub 源码与 tag | 源码、问题追踪和可复现构建入口 | 开发者、商店审核、构建器 |
| GitHub Release | 保存正式 Manager NRO；稳定 Release 是新版本发现信号 | 官方商店更新机器人、直接下载用户 |
| `api.lextuo.com` 签名 Manifest | 已安装 Manager 自更新、独立更新 Game Agent | ACNH-Manager 运行时 |

`api.lextuo.com/acnh/releases/` 的正式布局为：

```text
agent-manifest.json
agent-manifest.json.sig
agent-manifest.json.ed25519.sig
agent/<agentVersion>/{subsdk9,main.npdm,acnh-agent.version}
manager/acnh-manager-<appVersion>.nro
```

官方商店的 Manager 下载地址只使用 GitHub Release：

```text
https://github.com/acnh-game/acnh-manager/releases/download/v<版本>/acnh-manager-<版本>.nro
```

GitHub 是唯一源码远端，远端名为 `origin`。Gitee 不再接收源码、tag、Manifest、NRO 或 Release。
2.4.6 以前只读取 Gitee 的 Manager 因而不会再发现后续升级；2.4.6 及之后直接读取 API。

`acnh-agent` 是私有 GitHub 仓库，其源码、tag、Release 附件、raw 文件和 Actions 产物都要求认证。
Manager 的公开构建和用户下载不能依赖这些地址。Agent 的可执行 payload 由私有仓库构建、经发布
门控验证后上传公开 API；Manager 仓库保存签核证据，不把私有 GitHub URL 写进公开运行时清单。

长期版本事实只有一份：`Makefile` 的 `APP_VERSION`。Git tag、Release 标题、API Manifest、
商店版本和文件名都从它生成，不允许在另一处手工填写不同版本。

## 2. 产物边界

仓库保存文本、签名、Agent 发布记录和构建输入，不保存 Manager NRO：

- `packaging/agent/<版本>/` 是公开的 Agent 历史发布档案，保存 payload、版本、清单与签名证据。
  `acnh-agent` 源码仓库私有，不能作为公开审计入口，因此这里的二进制不是误提交的临时产物，而是
  有意保留的发布历史。已有版本目录不改；未来正式 Agent 版本只按相同格式追加新目录；
- `data/` 保存嵌入 NRO 的 bin2s 构建输入；
- `packaging/static/` 保存上传 API 的签名 Manifest 与签名；
- `build/release/acnh-manager-<版本>.nro` 保存待发布的临时正式产物，整个 `build/` 被 Git 忽略；
- GitHub Release 的版本化附件与 API 的版本化 Manager 路径保存实际发布二进制。发布工具拒绝覆盖
  已存在附件；要由平台强制禁止管理员替换附件，还须在仓库启用 GitHub immutable releases。
  当前仓库尚未启用该设置，因此“地址含版本号”不能单独当成平台级不可变保证。

因此源码提交、tag 和干净检出不会包含 Manager NRO。发布记录仍必须足以证明“当前提交应生成哪个
版本、大小与 SHA-256 是多少”：签名 Manifest 的 `manager` 对象记录版本、大小、哈希和 API URL，
Git 历史保存这份签名记录。GitHub Release API 另行记录附件大小与摘要。

正式发布链不得把 `build/release/` 加入 Git。`packaging/nro/` 不再存在；临时构建产物统一写进
`build/`。

## 3. 准备构建输入并生成干净候选 NRO

```bash
./tools/release.sh
```

`release.sh` 的完整链路：

| 步 | 动作 | 关键约束 |
|---|---|---|
| 0 | 前置检查 | Manager 与 acnh-agent 工作树必须干净；ACNH-Agent HEAD 恰有一个 `release-<版本>` tag |
| 1 | 容器内执行 acnh-agent `make release` 并验签 | 固定镜像与来源；agent 仓库只读，不改它的 `dist/` |
| 2 | 从原始 NPDM 派生 `main.npdm` | 每次重放并校验派生结果 |
| 3 | 导入经过门控的 Agent 发布包 | 写入 `packaging/agent-lock.json`、`packaging/agent/<版本>/` 与 `data/` |
| 4 | 从固定源码编译 hbl forwarder NSP | 仓库不保存编译后的 loader |
| 5 | 构建 Manager NRO | 构建脚本固定 `--release` 去掉开发探针；完整链此前可能已写入受跟踪输入，因此该候选可能带 `-dirty` |
| 6 | 暂存最终 NRO 并生成 API Manifest | 写 `build/release/acnh-manager-<版本>.nro` 与 `packaging/static/agent-manifest.json`，不写 `packaging/nro/` |
| 7 | 双签 API Manifest | `.sig` 服务旧 P-256 Manager，`.ed25519.sig` 服务当前客户端 |
| 8 | 核验锁、Agent、payload、Manifest、签名与 NRO | 传入 `--nro build/release/...`，证明 NRO 确实包含当前嵌入内容并由当前源码构建 |
| 9 | 生成商店打包输入 | 输出到被忽略的 `build/scratch/store/`，用于检查 `pkgbuild.json` 和商店布局 |

`./tools/release.sh --prepare-forwarder` 与续接的 `--manager-only` 仍是只更新 Manager 的两阶段
标准路径。第一阶段重建并提交 forwarder；第二阶段复用已锁定的 Agent，不重建 Agent。直接在同一次
构建中修改 forwarder 会让 NRO 带 `-dirty`，不能作为发布件。

Manager 的正式发布同时交付新 Agent 时，先用完整链从 `acnh-agent` 的正式 tag 构建、验签和导入，
把新版本按原格式追加到 `packaging/agent/<版本>/`、更新锁与 `data/`。提交这些构建输入后，再从
干净树运行 `--manager-only` 生成最终 Manager NRO；不要把 Agent 档案当作临时文件删掉或移动到
私有仓库的 Release。

完整链会在前置检查之后写入 Agent 导入记录、forwarder 或签名 Manifest，因此由同一次完整运行直接
打出的 NRO 可能带 `-dirty`。它适合准备发布记录和验证链路，不是可以上传的最终二进制。正式发布
应先把这些会被嵌入或用于认证的输入提交，再从干净 `main` 运行
`./tools/release.sh --manager-only`，生成带 `+release`、不带 `-dirty` 且 `src:` 哈希与当前树
一致的候选。发布工具会再次执行这项门禁并拒绝开发构建、脏构建或源码哈希不符的 NRO。

常用跳过项：

```bash
./tools/release.sh --skip-agent-build
./tools/release.sh --manager-only
./tools/release.sh --skip-nro --skip-store
./tools/release.sh --allow-dirty       # 只验证链，产物不是发布件
```

## 4. 提交应由 Git 保存的发布记录

典型 Manager 发布要提交：

- 新版本的 `packaging/agent/<版本>/`、`packaging/agent-lock.json` 与对应 `data/` 输入；
- 被 Agent 门控写入的现有发布材料；
- `packaging/static/agent-manifest.json` 与两份签名；
- `APP_VERSION`、forwarder、商店文案、版本化源码和发布说明等本次实际变化；
- 下一版本 GitHub Release 要直接使用的公开说明文件。

正式发布按两次提交准备：

1. 先提交 `APP_VERSION`、Agent/forwarder 等会被嵌入或用于认证的输入；
2. 从干净树运行 `./tools/release.sh --manager-only`，得到无 `-dirty` 的最终候选；
3. 再提交本次生成的 `packaging/static/` 清单、签名与公开 Release 说明；
4. 确认候选仍通过发布工具门禁后，把 `v<版本>` 打到第二个提交。

不要提交：

- `build/release/acnh-manager-<版本>.nro`；
- `build/scratch/store/` 下的生成文件；
- `packaging/nro/` 或任何 Manager `.nro`。

准备好第二个提交和 tag 后只推送一个远端：

```bash
git push origin main
git tag v<版本>
git push origin v<版本>
```

tag 必须指向最终包含签名发布记录的提交。Release 在后续步骤建立，不通过移动 tag 修改已经发布的版本。

## 5. 先发布签名 API

Manager 运行时与 Agent 独立更新不经过 GitHub Release。上传 API 时显式传入刚刚验证的最终 NRO：

```bash
python3 tools/publish-static-release.py \
    --nro build/release/acnh-manager-<版本>.nro \
    --apply
```

脚本先运行完整发布自检，再上传 Agent 三件套、版本化 Manager NRO、两份签名，最后原子替换稳定
Manifest；它拒绝覆盖内容哈希不同的不可变版本化文件，并在上传后回读字节、缓存头、MIME、Range
和目录禁列。

只允许更新 Agent 时，不必重建 Manager 或重新上传 NRO：

1. `import-agent-release.py --remote-only` 以现有 `packaging/static/agent-manifest.json` 中的
   `manager` 对象为基础，写入新 Agent 记录并更新静态 Manifest；
2. 重新双签；
3. 不带 `--nro` 运行 `publish-static-release.py --apply`。脚本不上传、不覆盖 Manager 文件，
   而是核验 API 上已有不可变 Manager NRO 的哈希与签名 Manifest 一致。

API 上传成功后才能让官方商店看到同一新版本。否则新 Manager 可能先由商店安装，但它对应的运行时
自更新地址尚不存在。

## 6. GitHub Release 是商店发现输入

### 6.1 为什么必须有稳定 Release

官方商店仓库 `fortheusers/switch-hbas-repo` 的 CI 只构建和部署已经进入 `packages/` 的元数据。
新版本发现由独立服务 `fortheusers/update-checker` 完成：

1. 服务周期扫描商店中每个包的 `info.url`；
2. ACNH-Manager 的 URL 指向 GitHub 仓库，因此它读取该仓库的最新正式 Release；
3. 它把 tag 去掉前导 `v` 后与商店当前版本比较；
4. 版本不同就用 Release 附件 URL 创建标题为 `[auto] Update ...` 的商店元数据 PR；
5. 机器人自己创建的 `[auto]` PR 满约 12 小时且其检查允许时会被自动合并；
6. 合并触发商店仓库 CI，重建并部署 CDN 包。

GitHub `releases/latest` 只看已发布、非 draft、非 prerelease 的版本。因此 Release 必须：

- 使用准确的 `v<版本>` tag；
- 在附件上传并核对后才正式发布；
- 标成稳定版本，而不是 prerelease；
- 只附一个同名 Manager NRO，不附校验文件、签名或其他二进制。

机器人按附件 URL 的字符串相似度更新现有商店资产，并不检查附件内容；多个附件可能让它选中错误
文件。SHA-256 写在 Release 正文中，不另建附件。

### 6.2 Release 正文同时是商店更新文案

机器人会抽取 Release 正文来写商店 `changelog`，并保留旧内容。因此正文是公开商店文案，不是内部
工程日志：

- 用简短中英文说明最重要的用户可见变化；
- 不写私有 API 域名、内部部署、工具代称或调试细节；
- 不复制整个开发发布说明；
- 提交到版本库后再用于创建 Release，保证正文对应固定版本。

### 6.3 先建 draft、校验、再发布

本地工具把两步分开，避免半上传的 Release 被机器人发现：

```bash
# 创建或续接 draft，上传唯一 NRO，核对大小与 GitHub 计算的 SHA-256
python3 tools/publish-github-release.py \
    --nro build/release/acnh-manager-<版本>.nro \
    --notes-file <公开商店说明.md> \
    --prepare

# 人工检查 draft 的标题、正文、tag 与唯一附件后正式发布
python3 tools/publish-github-release.py --publish
```

工具在操作前要求：

- version 与 `APP_VERSION`、签名 Manifest 和 NRO 文件名一致；
- NRO 大小和 SHA-256 与签名 Manifest 的 `manager` 对象逐项一致；
- NRO 是不含开发辅助且不带 `-dirty` 的 `+release` 构建，源码哈希等于当前树；
- 当前分支是 `main`，工作树干净，`v<版本>` 指向 HEAD；
- GitHub 的 `origin/main` 与远端 `v<版本>` 都指向该提交；
- Release 最终恰好只有一个指定 NRO，附件状态为已上传，GitHub 记录的 `sha256:` 摘要等于本地结果。

`--prepare` 对已存在的同名 draft 采用续接语义：附件完全一致时通过，缺失时上传，附件不一致或
多出其他文件时拒绝。`--publish` 只发布已经通过上述核验的 draft，并明确设为最新稳定版。

不需要一开始就把正式构建迁入 GitHub Actions。Release 附件来自本地受控构建链并不影响机器人；
把发布私钥、原始 NPDM 和完整容器构建搬入云端是独立的安全与供应链变更，只有单独评估后才能做。

### 6.4 商店 PR 与等待窗口

正常情况下不提交手工 PR，等待 `DragoniteBot` 根据正式 Release 创建 `[auto]` PR。机器人是周期
轮询而不是 Release webhook，因此不会在发布瞬间出现。进入 PR 后仍应检查：

- `info.version` 等于 Release tag（不含 `v`）；
- `update` 资产指向 GitHub Release 的同名 NRO；
- changelog 没有私有域名或内部工程信息；
- PR 只改预期商店包文件。

机器人的公开实现存在两个边界：

- 只自动合并由它创建、标题以 `[auto]` 开头且满约 12 小时的 PR；我们自己创建的普通 PR 不满足。
- 历史实际状态显示它并非对所有满足源码条件的包都会立即创建 PR。若等待后没有 `[auto]` PR，可以
  手工从最新 `upstream/main` 提交元数据 PR，`pkgbuild.json` 直接使用上述 GitHub Release URL；
  若上一版 manager PR 仍未合并，先关闭旧 PR 和旧分支，再提交替代 PR。

手工 PR 的标题、正文和评论不写运行时私有发布域名。商店元数据不决定 Manager 的运行时更新源。

## 7. 发布后核验

手工提交记录、运行 API 和 GitHub Release 都完成后执行：

```bash
python3 tools/check-distribution.py \
    --nro build/release/acnh-manager-<版本>.nro
```

它核对：

- 本地最终 NRO 与本地签名 Manifest 的版本、大小、SHA-256；
- API 版本化 NRO、API Manifest、签名与 Agent 版本化 payload；
- GitHub `releases/latest`、非 draft/非 prerelease 状态、唯一同名附件的 URL/大小/摘要与签名
  Manifest；
- 官方商店当前版本，默认只打印 `current/PENDING`，加 `--require-store` 才把落后判失败。

不带 `--nro` 时仍可用签名 Manifest 与四个远端字节互证，适合在没有本地构建产物的机器上检查已发布
渠道；带 `--nro` 才能再证明手头候选二进制就是线上那一份。

“全渠道发布完成”要求 API 已回读、GitHub Release 已正式发布、`check-distribution.py` 通过，并且
官方商店已到当前版本。`tools/release.sh` 只准备构建输入，不声称发布完成。

## 8. 历史 NRO 迁移规则

截至 2.5.0 的旧流程把 Manager NRO 提交在 `packaging/nro/`。迁移时逐个下载 API 的版本化副本并与
仓库文件比较 SHA-256；19 个历史文件全部一致后才从当前树删除。副本仍保留在 API 和 Git 历史中。

GitHub Release 不是源码仓库的备份目录，也不应为了清空一个目录而批量制造历史版本：

- 对已经有正式 tag 和 Release 的版本，同名 NRO 可以作为该 Release 的附件；
- GitHub 上原本没有 tag 的中间构建不能补造“正式版本”；
- 不把多个历史 NRO 塞进一个 Release，以免商店机器人把该 Release 当成普通新版本并误选附件；
- 只为真正对外发布、具备最终 tag 的版本创建 Release；
- 删除仓库二进制前必须证明至少一个长期地址仍保存相同 SHA-256 的副本，优先是 API 版本化路径。

本次迁移不为缺少附件的旧 Release 补传二进制，也不为其余历史 tag 补建 Release。已经存在的
`v2.4.7`、`v2.5.0` Release 继续保留各自唯一的同名附件；其余历史文件由 API 版本化路径和 Git
历史保存。GitHub Release 从下一个正式版本开始承担稳定发布与商店更新发现职责。

当前仓库不再新增任何 Manager NRO 跟踪文件。后续每个正式版本按第 5、6 节写入 API 与独立 GitHub
Release，不再修改 `packaging/nro/`。
