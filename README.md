# byggrime

byggrime 是为 Void Linux 下的纯 Wayland 与 Sway/SwayFX 环境开发的中文输入法前端。它使用 Wayland 的 input-method-unstable-v2 和 virtual-keyboard-unstable-v1 协议，并基于 librime 工作。

项目自带两个纯 YAML 的 Rime 输入方案：

- `byggrime_zirjma`：自然码双拼（默认）
- `byggrime_pinyin`：全拼

启动时默认处于英文模式；中文模式下默认输出简体中文和全角标点。实现不依赖 X11、fcitx、ibus、rime-ice 或 Lua。

> 本项目只面向 Void Linux + 纯 Wayland + Sway/SwayFX。当前开发和测试环境为 Void Linux、SwayFX 0.6（Sway 1.12）、wlroots 0.20。不保证其他发行版、Wayland 合成器或桌面环境能够正常运行。

## 依赖

以下包名基于 Void Linux 的 XBPS 包。其他发行版不保证使用相同包名，也不保证提供这些包。

### 运行时依赖

- Sway / SwayFX：Void 包名为 `sway`、`swayfx`。两者使用同一套 Sway/Wayland 输入协议，都可作为运行环境；当前开发和测试环境为 SwayFX 0.6 / Sway 1.12。
- `librime`
- `rime-plum`：提供 `/usr/share/rime-data` 和朙月词库。本项目只使用这些共享数据，不使用 plum 的方案管理功能。
- `wayland`
- `libxkbcommon`
- `freetype`
- `noto-fonts-cjk-sans`：提供候选框固定使用的 `NotoSansCJK-Regular.ttc`。

除 Sway/SwayFX 外的运行包可以用 XBPS 安装：

```sh
sudo xbps-install -S librime rime-plum wayland libxkbcommon freetype noto-fonts-cjk-sans
```

使用本文的 swaybar 示例时还需要 `pgrep`，它由 `procps-ng` 提供。

### 编译时依赖

- `clang`
- `make`
- `pkg-config`
- `wayland-devel`：提供 `wayland-scanner` 和 Wayland 头文件
- `libxkbcommon-devel`
- `librime-devel`
- `freetype-devel`
- `kernel-libc-headers`：提供 `<linux/input-event-codes.h>`
- `diffutils`：`make install` 使用 `cmp` 判断方案文件是否变化
- `git`：获取源码时需要

```sh
sudo xbps-install -S clang make pkg-config wayland-devel libxkbcommon-devel \
    librime-devel freetype-devel kernel-libc-headers diffutils git
```

## 获取源码

```sh
git clone https://codeberg.org/ortzikantu/byggrime.git
cd byggrime
```

## 编译和安装

```sh
make install
```

`make install` 会先完成构建，然后以当前用户权限安装，不需要 root：

- 构建产物位于 `build/`，最终二进制是 `build/byggrime`
- 二进制安装到 `~/.local/bin/byggrime`
- 配置安装到 `~/.config/byggrime/config`，已有配置不会被覆盖
- 两个方案安装到 `~/.local/share/byggrime/`
- 自动创建 `~/.local/bin`、`~/.config/byggrime` 和 `~/.local/share/byggrime`
- 在 `~/.bashrc` 中加入 `~/.local/bin` 的 PATH 配置；如果已有 `~/.bashrc`，修改前会生成 `.bashrc.byggrime.bak.<时间戳>` 备份
- 重复执行不会重复追加 PATH 配置

安装完成后需要新开一个终端，或者执行：

```sh
source ~/.bashrc
```

这样当前交互式 shell 才能解析到 `byggrime` 命令。

## 使用方法

在 Sway 会话中启动：

```sh
byggrime
```

不带参数时启动输入法。支持以下命令行参数：

```sh
byggrime -h
byggrime --help
byggrime -v
byggrime --version
```

- `-h` / `--help`：显示用法
- `-v` / `--version`：显示版本号
- 参数写错时显示帮助并退出
- 默认无参数启动

输入行为：

- 启动时默认为英文模式
- 单独轻按 Shift 在中文和英文模式之间切换
- 中文拼写过程中按 Shift 会取消预编辑并切到英文
- Shift 加其他键不会触发模式切换
- 英文模式完全绕过 Rime，没有预编辑、候选框或 commit，按键直接转发给应用
- 修改配置后需要重启 byggrime

## 配置

配置文件位于：

```text
~/.config/byggrime/config
```

示例：

```ini
# 输入方案：byggrime_zirjma 或 byggrime_pinyin
schema = byggrime_zirjma

# 简繁：simplified 或 traditional
script = simplified

# 标点：fullwidth 或 halfwidth
punctuation = fullwidth
```

说明：

| 配置项 | 可选值 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `schema` | `byggrime_zirjma` / `byggrime_pinyin` | `byggrime_zirjma` | 自然码双拼或全拼 |
| `script` | `simplified` / `traditional` | `simplified` | 简体或繁体输出 |
| `punctuation` | `fullwidth` / `halfwidth` | `fullwidth` | 中文全角标点或英文半角标点 |

`punctuation` 在中文模式下同时作用于空闲和拼写中的标点；英文模式不经过 Rime，标点保持半角。全角标点使用 Rime 的标点处理器，某些带多个标点候选的符号可能出现候选列表。

## swaybar 显示输入法状态

byggrime 在运行期间维护一个状态文件：

```text
$XDG_RUNTIME_DIR/byggrime-mode
```

内容为 `zh` 或 `en`：

- 启动时写入 `en`
- 单独按 Shift 切换模式后更新为 `zh` 或 `en`
- 正常退出，以及收到 `SIGTERM`、`SIGINT`、`SIGHUP`、`SIGQUIT` 时删除
- `SIGKILL` 无法清理文件，但 swaybar 示例会同时用 `pgrep -x byggrime` 判断进程，不在运行时不会显示

一个 swaybar 状态脚本示例：

```sh
get_ime() {
    local f

    pgrep -x byggrime >/dev/null 2>&1 || return
    if [ -n "${XDG_RUNTIME_DIR:-}" ]; then
        f="${XDG_RUNTIME_DIR}/byggrime-mode"
    else
        f="${HOME}/.local/share/byggrime/mode"
    fi
    [ -r "$f" ] || return
    tr -d '\n' < "$f"
}
```

在状态脚本的 `parts` 列表中加入类似的项目：

```sh
ime=$(get_ime)
[ -n "$ime" ] && parts+=("{\"full_text\":\"$(escape_json "ime:${ime}")\",\"separator\":true,\"separator_block_width\":18}")
```

这段逻辑只读取 byggrime 写出的状态，不会修改 byggrime 的配置。你的 swaybar 脚本被修改后，需要执行 `swaymsg reload` 或重新登录才会生效。

## Sway 使用配置

在 Sway 配置中加入后台启动：

```text
exec ~/.local/bin/byggrime &
```

说明：

- 使用绝对路径，避免 Sway 启动环境中 PATH 还没有包含 `~/.local/bin`
- Sway 和 SwayFX 使用同一套 input-method / text-input 协议，不需要 fcitx、ibus 或 `XMODIFIERS`
- `exec` 会在 Sway 启动时执行；修改 Sway 配置后需要重新登录或重启 Sway
- 已经运行的 byggrime 进程不会因为 `~/.bashrc` 的 PATH 变化而更新环境，所以这里直接使用绝对路径

## 开发提示

- 本项目不接受 PR，也不接受补丁
- 需要自定义时，请根据 GPL-3.0 开源协议自行 fork 并修改
- 项目只针对 Void Linux + 纯 Wayland + Sway/SwayFX；不打算适配其他 Wayland 合成器、桌面环境或发行版
- 源码中保留 `rime/` 和 `config.example` 作为源文件；实际运行时读取 `~/.config/byggrime/` 和 `~/.local/share/byggrime/` 中的文件

## 开源协议

本项目使用 **GPL-3.0** 开源协议。完整协议文本见 [LICENSE](LICENSE)。

自然码双拼的键位和拼写规则参考了 Rime 官方的 `rime-double-pinyin`（GPL-3.0）。
