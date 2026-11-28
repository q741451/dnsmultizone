# dnsmultizone

[English](#english) | [中文](#中文)

---

<a id="english"></a>
## English

An epoll-based multi-zone (multi-upstream) DNS forwarder for Linux. It can split DNS queries across different upstream DNS servers (`zoneList`) based on policies matching the destination IP ranges resolved. A zone's upstream may come from a `resolv.conf`-style file, which is watched via inotify and reloaded on change.

### Features

- High-performance async networking based on `epoll`
- Multi-zone (multi-upstream DNS) query splitting/forwarding
- Splits on A, AAAA and the `ipv4hint`/`ipv6hint` carried by SVCB/HTTPS records
- Dual-stack: listens on IPv4 and IPv6, upstreams may be either family
- `ipList` files are read at start; restart after editing them
- Pure C++11 + POSIX syscalls, no third-party dependencies, fully static-linkable
- Single JSON config file, parsed with the bundled cJSON

### Quick start

#### Build locally

```bash
make
./dnsmultizone -c config/DNSMZConfig.json -b 0
```

Command-line options:

| Flag | Description |
|---|---|
| `-c <file>` | Path to the config file, defaults to `DNSMZConfig.json` |
| `-l <file>` | Log output file (used together with `-b 1` daemon mode) |
| `-b <0/1>`  | Whether to run as a background daemon |
| `-p <port>` | Override the config file's listen port (`serverPort`) |
| `-v`        | Verbose: also log per-query debug messages |

#### Example config

See [`config/DNSMZConfig.json.example`](config/DNSMZConfig.json.example). Field reference:

- `bindIP` / `serverPort`: local listen address and port. `::` serves IPv4 and IPv6 clients on one socket. An IPv6 answer leaves from the address the query was sent to, so queries redirected (REDIRECT) to the port are answered correctly on an interface with several IPv6 prefixes
- `zoneList`: routing rule groups, matched in ascending `priority` order. A zone's answer is released only after the answers of all zones with a lower `priority` value have been judged not to belong to them. Zones with the same `priority` form one level: the first of them to match wins; if several already match when the level's turn comes, the one written first in the file wins. An answer that carries no judgeable address (NODATA, NXDOMAIN, SERVFAIL, types without addresses) counts as a match, at a level as everywhere else. Give zones the same `priority` only if their address lists do not overlap
  - `dnsIP` / `dnsPort`: the upstream DNS used by this zone, IPv4 or IPv6 (or use `resolvFile` to point at a `resolv.conf`-style file that is auto-watched for changes)
  - `ipList`: list of IP-range rule files that must match for this zone to hit; `inverseIPList` inverts the match, `deny` rejects on match. `family` (`4` or `6`, required) says which family the file holds; an address of the other family in it is an error. One address or CIDR per line; `#` starts a comment and whitespace is ignored; anything else is an error. A zone takes part in A / AAAA queries only if it has a list of that family, and judges the SVCB / HTTPS hints of those families only; zones not taking part are not asked
  - Only an answer judged not to belong to the zone lets the query move on. A zone whose upstream fails (unavailable, send error, ICMP error, an answer that cannot be parsed) holds the zones after it, as a lost answer does; only a match of a same-level zone still wins. When every zone's answer is judged not to belong, the first zone's answer is returned (the first zone is always asked)
  - `denyNXDomain`: optional, default `false`. Set it only for an upstream that blocks domains by answering `NXDOMAIN`, so that answer falls through to the next zone instead of being returned as-is
  - `dropIPv4` / `dropIPv6`: optional, default `false`, for a zone whose exit lacks that family. When this zone's answer wins: A / AAAA answers come back empty, SVCB / HTTPS lose only `ipv4hint` / `ipv6hint` (ALPN stays)
  - `soMark`: optional, default `0` (disabled). Sets `SO_MARK` on the upstream socket before `connect()` (accepts an integer or `"0x..."` hex string), so firewall / policy routing can steer this zone's upstream queries to a specific exit
  - `protocol`: optional, `"udp"` (default) or `"tcp"`. Uses RFC 1035 DNS-over-TCP (2-byte length prefix) to talk to this zone's upstream

### Cross-compiling / static multi-arch binaries

The project cross-compiles using the [`abcfy2/muslcc-toolchain-ubuntu`](https://hub.docker.com/r/abcfy2/muslcc-toolchain-ubuntu) Docker image, which repackages the full [musl.cc](https://musl.cc) toolchain catalog and publishes it on Docker Hub (one image tag per target triple). This avoids depending on direct HTTP downloads from musl.cc (which are known to hang / time out) while still getting a fully static musl build — no libc dependency at all — for every architecture, including x86_64 and soft-float MIPS, which aren't available as musl images anywhere else.

GitHub Actions (`.github/workflows/release.yml`) automatically builds static binaries for the following architectures. Note: this image only ships the bare cross-compiler, not a full build environment, so each job installs `make` via `apt-get` inside the container before building.

| Arch | Notes | Toolchain tag | Artifact name |
|---|---|---|---|
| x86_64 | General PC / server | `x86_64-linux-musl` | `dnsmultizone-linux-x86_64` |
| aarch64 | 64-bit ARM (Raspberry Pi 4, newer routers) | `aarch64-linux-musl` | `dnsmultizone-linux-aarch64` |
| armv7-hf | 32-bit ARM hard-float (mainstream modern router SoCs) | `arm-linux-musleabihf` | `dnsmultizone-linux-armv7-hf` |
| armv5-sf | 32-bit ARM soft-float (old / low-end routers) | `arm-linux-musleabi` | `dnsmultizone-linux-armv5-sf` |
| mips-sf | MIPS big-endian soft-float (FPU-less router SoCs) | `mips-linux-muslsf` | `dnsmultizone-linux-mips-sf` |
| mipsel-sf | MIPS little-endian soft-float (common on MTK/Ralink routers) | `mipsel-linux-muslsf` | `dnsmultizone-linux-mipsel-sf` |

**Triggers:**

- Push to `main` / open a PR: builds all architectures and uploads them as Actions artifacts for testing, no Release is created
- Push a tag (e.g. `v1.0.0`): builds all architectures and automatically creates a GitHub Release with all binaries plus a `SHA256SUMS.txt` checksum file

To cut a new release:

```bash
git tag v1.0.0
git push origin v1.0.0
```

#### Local cross-compiling (optional)

To reproduce the CI cross-compile flow locally (requires Docker installed and running):

```bash
./scripts/build.sh            # build all architectures, output in dist/
./scripts/build.sh aarch64    # build a single architecture
```

### Project layout

```
.
├── Makefile                      # supports CXX/CXXFLAGS/LDFLAGS overrides; `make` alone does a static local build
├── src/                          # source code
├── config/                       # example config
├── scripts/build.sh              # local multi-arch cross-compile script
└── .github/workflows/release.yml # CI: multi-arch build + auto release
```

### License

Released under [GPL-3.0](LICENSE).

---

<a id="中文"></a>
## 中文

基于 epoll 实现的 Linux 多分区（多上游）DNS 转发服务。可根据目标域名解析结果所属 IP 段等策略，将 DNS 查询分流到不同的上游 DNS 服务器（`zoneList`）。Zone 的上游可以取自 `resolv.conf` 风格的文件，用 inotify 监听，变化后重新读取。

### 特性

- 基于 `epoll` 的高性能异步网络模型
- 多 Zone（多上游 DNS）分流转发
- 分流依据涵盖 A、AAAA，以及 SVCB/HTTPS 记录携带的 `ipv4hint`/`ipv6hint`
- 双栈：监听端同时服务 IPv4 与 IPv6，上游地址两族皆可
- `ipList` 文件在启动时读取，修改后需重启
- 纯 C++11 + POSIX 系统调用实现，无第三方依赖，可完全静态编译
- 单文件配置（JSON），基于内置的 cJSON 解析

### 快速开始

#### 本地编译

```bash
make
./dnsmultizone -c config/DNSMZConfig.json -b 0
```

命令行参数：

| 参数 | 说明 |
|---|---|
| `-c <file>` | 配置文件路径，默认为 `DNSMZConfig.json` |
| `-l <file>` | 日志输出文件（配合 `-b 1` 后台模式使用）|
| `-b <0/1>`  | 是否以后台守护进程模式运行 |
| `-p <port>` | 覆盖配置文件中的监听端口（`serverPort`）|
| `-v`        | 输出调试日志（逐个查询的明细）|

#### 配置文件示例

参见 [`config/DNSMZConfig.json.example`](config/DNSMZConfig.json.example)，字段说明：

- `bindIP` / `serverPort`：本地监听地址和端口。填 `::` 时一个 socket 同时服务 IPv4 和 IPv6 客户端。IPv6 应答从查询发到的那个地址发出，接口有多个 IPv6 前缀时，REDIRECT 到这个端口的查询也能正确应答
- `zoneList`：按 `priority` 从小到大依次匹配的分流规则组。`priority` 更小的 Zone 的应答都判定不属于自己，才放行后面的应答。`priority` 相同的 Zone 是同一级：其中谁先命中给谁；轮到这一级时已有几个命中，取文件里写在前面的。不带可判定地址的应答（NODATA、NXDOMAIN、SERVFAIL、不携带地址的类型）照样算命中，同级内也一样。只有 IP 列表互不重叠的 Zone 才设相同的 `priority`
  - `dnsIP` / `dnsPort`：该 Zone 使用的上游 DNS，IPv4 或 IPv6 均可（也可用 `resolvFile` 指向一个 `resolv.conf` 风格文件，自动监听变化）
  - `ipList`：命中该 Zone 需要满足的 IP 段规则文件列表，`inverseIPList` 表示反选，`deny` 表示命中即拒绝。`family`（`4` 或 `6`，必填）声明文件里是哪一族地址，混入另一族即报错。文件每行一个地址或网段，`#` 起为注释，空白忽略，其他内容即报错。Zone 有某一族的列表才参与该族的 A / AAAA 查询，SVCB / HTTPS 也只判它有列表的那一族的 hint；不参与的 Zone 不发查询
  - 只有判定不属于本 Zone 的应答才让位。上游出错（不可用、发送失败、ICMP 报错、应答解析不了）的 Zone 和应答没回来一样挡住后面的 Zone，只有同级 Zone 的命中仍可胜出。所有 Zone 的应答都判定不属于自己时，返回第一个 Zone 的应答（第一个 Zone 总会查询）
  - `denyNXDomain`：可选，默认 `false`。仅在上游用 `NXDOMAIN` 屏蔽域名时开启，使该应答顺延到下一个 Zone，而不是如实返回
  - `dropIPv4` / `dropIPv6`：可选，默认 `false`，用于出口缺这一族的 Zone。本 Zone 的应答胜出时：A / AAAA 应答清空，SVCB / HTTPS 只去掉 `ipv4hint` / `ipv6hint`（ALPN 保留）
  - `soMark`：可选，默认 `0`（不打标）。在 `connect()` 前为该 Zone 的上游 socket 设置 `SO_MARK`（支持整数或 `"0x..."` 十六进制字符串），便于防火墙/策略路由将本 Zone 上游查询导向指定出口
  - `protocol`：可选，`"udp"`（默认）或 `"tcp"`，使用 RFC 1035 TCP DNS（2 字节长度头）向该 Zone 上游查询

### 交叉编译 / 多架构静态可执行文件

项目使用 [`abcfy2/muslcc-toolchain-ubuntu`](https://hub.docker.com/r/abcfy2/muslcc-toolchain-ubuntu) 这个 Docker 镜像进行交叉编译——它把 [musl.cc](https://musl.cc) 的完整工具链目录原样打包分发到了 Docker Hub 上（一个工具链三元组对应一个镜像 tag）。这样既避免了直连 musl.cc 下载（该站点经常连接卡住/超时）的不稳定问题，又能给全部架构都编出真正的静态 musl 二进制——完全不依赖任何 libc，包括 x86_64 和 MIPS 软浮点这两个在其他常见交叉编译 Docker 镜像方案（如 dockcross）里都拿不到 musl 版本的架构。

GitHub Actions（`.github/workflows/release.yml`）会自动为以下架构构建静态二进制。提醒一下：这个镜像只打包了裸交叉编译器，没有完整构建环境，所以每个 job 会在容器内先用 `apt-get` 装一下 `make` 再编译。

| 架构 | 说明 | 工具链 tag | 产物文件名 |
|---|---|---|---|
| x86_64 | 通用 PC / 服务器 | `x86_64-linux-musl` | `dnsmultizone-linux-x86_64` |
| aarch64 | 64 位 ARM（树莓派4等/新款路由器） | `aarch64-linux-musl` | `dnsmultizone-linux-aarch64` |
| armv7-hf | 32 位 ARM 硬浮点（主流现代路由器 SoC） | `arm-linux-musleabihf` | `dnsmultizone-linux-armv7-hf` |
| armv5-sf | 32 位 ARM 软浮点（老旧/低端路由器） | `arm-linux-musleabi` | `dnsmultizone-linux-armv5-sf` |
| mips-sf | MIPS 大端软浮点（无 FPU 路由器 SoC） | `mips-linux-muslsf` | `dnsmultizone-linux-mips-sf` |
| mipsel-sf | MIPS 小端软浮点（MTK/Ralink 等常见路由器 SoC） | `mipsel-linux-muslsf` | `dnsmultizone-linux-mipsel-sf` |

**触发方式：**

- push 到 `main` 分支 / 提 PR：仅编译全部架构并上传为 Actions Artifact，方便测试，不发布 Release
- push tag（如 `v1.0.0`）：编译全部架构，并自动创建 GitHub Release，附带全部二进制及 `SHA256SUMS.txt` 校验文件

发布一个新版本：

```bash
git tag v1.0.0
git push origin v1.0.0
```

#### 本地交叉编译（可选）

如果想在本地复现 CI 的交叉编译流程（需要本机已安装并可正常使用 Docker）：

```bash
./scripts/build.sh            # 编译全部架构，产物在 dist/
./scripts/build.sh aarch64    # 只编译指定架构
```

### 项目结构

```
.
├── Makefile                      # 支持 CXX/CXXFLAGS/LDFLAGS 覆盖，默认 make 即本机静态编译
├── src/                          # 源代码
├── config/                       # 示例配置
├── scripts/build.sh              # 本地多架构交叉编译脚本
└── .github/workflows/release.yml # CI: 多架构编译 + 自动发布
```

### License

本项目基于 [GPL-3.0](LICENSE) 协议开源。
