# Lattice 专用浏览器

`浏览器/lattice-browser` 是一个原生 macOS 窗口的页面浏览器。页面用独立的 **Schermtaal** 页面语言书写，渲染、布局、控件、点击区、窗口和页面求值器都随本目录提供。它不是 Web 浏览器，不解析 HTML/CSS/JS，也不使用 WebView。

![Lattice 浏览器：已用 C 解释器求解 getallenpuzzel 后的页面](../文档/截图/Lattice浏览器.png)

## 目录

```text
浏览器/
├── README.md
├── Makefile
├── lattice-browser           # 可执行程序
├── 源码/
│   ├── main.rs               # 入口
│   ├── host.rs               # 页面宿主数据，连接 C 解释器 API
│   ├── gfx.rs                # RGBA 位图画布、CoreText 字形、AppKit 窗口
│   └── scherm.rs             # Schermtaal：词法、解析、求值、布局、绘制、浏览器
├── 页面/
│   ├── werkbank.scherm       # 工作台：模型、求解、结果矩阵
│   ├── taal.scherm           # Lattice 语言介绍
│   ├── scherm.scherm         # 页面语言介绍
│   └── help.scherm           # 快捷键和命令说明
└── tests/
    └── test.sh               # 43 条浏览器验收
```

## 构建和运行

在仓库根目录：

```bash
make -C 浏览器
```

这会先把 C 解释器核心编译成静态库，再用系统 `rustc` 编译浏览器。构建只需要系统 Clang、Rust 标准库和 macOS 的 AppKit / CoreGraphics / CoreText；不下载第三方 crate，不运行 npm/pip，也不需要预先安装别的窗口框架。

```bash
./浏览器/lattice-browser                        # 打开窗口，默认是 lattice://werkbank
./浏览器/lattice-browser --blad scherm           # 打开页面语言说明页
./浏览器/lattice-browser --voorbeeld 3           # 默认打开工作台并载入内置示例 3
./浏览器/lattice-browser --out frame.ppm         # 不开窗口，渲染 1080×720 PPM
./浏览器/lattice-browser --dump --keys 'oplossen\n'   # 文本摘要，适合脚本和测试
./浏览器/lattice-browser --help
```

`--out` 和 `--dump` 使用同一个页面求值和布局路径，区别只是前者写入 PPM 帧、后者写一控件一行的文本摘要。`--keys` 可按 `\n`、`\b`、`\t`、`\e` 回放按键；`--klik X,Y` 在画布坐标上模拟一次左键点击；`--width` / `--height` 控制渲染尺寸（最小 640×420）；`--lijst` 列出四个内置页面；`--blad` 选择内置页面；位置参数可以打开一个外部 `.scherm` 文件。

窗口打开后，可以在底部命令行输入：

```text
oplossen       运行当前源码（由 C 解释器执行）
voorbeeld N   载入内置示例 1..5
wissen         清除源码、输出和求解结果
bewerken       在浏览器内编辑源码；Esc 保存
help / taal / scherm / werkbank    跳转页面
terug / vooruit / volgende          页面历史或下一个页面
blad <naam>                          按页面名跳转
afsluiten                            关闭窗口
```

按钮和示例列表也可以点击。编辑快捷键是浏览器自己的窗口事件路径，不是网页表单。

## 页面语言

Schermtaal 是一个与 Lattice 不同的语言，文件后缀 `.scherm`。一个页面由 `scherm "名称" { ... }` 包裹，可以声明变量、条件、`voor` 循环；控件有 `kader`、`vlak`、`tekst`、`lijn` 和 `knop`。页面在每次绘制时，从宿主上下文（`staat.*`、`blad.*`、`voorbeelden`、`grammatica`、`hulp`、`merk`）求值出绝对坐标的控件树，再由 `gfx.rs` 画到项目自己的 RGBA 位图。

```scherm
scherm "klein" {
  tekst { links = 18 boven = 18 tekst = "hallo " + tekst(lengte(voorbeelden)) }
  knop { links = 18 boven = 54 label = "Werkbank" actie = "werkbank" }
}
```

完整词法、表达式、属性、宿主字段、点击区、渲染管线和限制见 [Schermtaal 页面语言](../文档/Schermtaal页面语言.md)。也可以在窗口里打开 `--blad scherm` 或 `--blad taal` 看内置说明。

## 与 C 解释器的关系

Lattice 解释器只有 C 语言版，源码在 [`../解释器/C语言版`](../解释器/C语言版)。浏览器自己的页面语言求值器是 Rust；当 Werkbank 的“运行”或 `oplossen` 需要执行 Lattice 源码时，`源码/host.rs` 调用该 C 核心的公共 API：

- `lattice_run_source` 返回 `LatticeResult`：输出、错误行、解数、求解赋值数，以及求解块内捕获的打印行（用于右侧解矩阵）。
- 浏览器不实现第二套 Lattice 解释器；`lattice-browser` 只链接 C 核心的静态库。

原生窗口、RGBA 位图、CoreText 文本和点击区由 `gfx.rs`、`scherm.rs` 自己实现。程序不依赖 WebView，也不使用 HTML/CSS/JS 资源；四个页面和五个 Lattice 示例都在编译时嵌入可执行文件，运行时不需要页面文件或示例文件。`lees` 是 Lattice 源码自己的文件读取能力，相对路径基于浏览器进程的当前目录。

## 测试

```bash
make -C 浏览器 test
```

或进入本目录执行 `bash tests/test.sh`。43 条断言覆盖：构建、内置页面、页面求值、C 核心求解和解矩阵、点击区、外部 `.scherm` 页面、错误处理、PPM 导出，以及原生窗口启动。窗口测试默认会打开浏览器约一秒再关闭；在没有图形会话的环境中可设置 `LATTICE_BROWSER_SKIP_WINDOW=1` 跳过这一条。测试细节和整体验证见 [测试说明](../文档/测试说明.md)。
