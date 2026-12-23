# Lattice

**Lattice** 是一门用荷兰语关键字和错误消息书写的通用编程语言，内建有限域约束建模与求解。除了变量、分支、循环、函数和文件读取，还可以声明取值域和模型变量、写约束，再让求解器枚举所有满足约束的赋值。

这个仓库包含：

- **解释器，只有 C 语言版**：C11 手写词法分析器、解析器、静态检查器、解释器和求解器；提供命令行、交互 REPL 和可双击的 macOS 原生应用。
- **专用浏览器**：一个原生窗口浏览器，页面由独立的页面语言 **Schermtaal** 描述，渲染器、布局、控件和点击区都是自己的实现。浏览器的 Werkbank 页面运行 Lattice 程序时，调用的是同一个 C 解释器内核。
- **详细语法规则和入门教程**：从环境准备、第一行代码到约束求解的完整规则。
- **源码、可执行程序和测试**：每个组件都有可复现的构建与验收脚本。

## 从哪里开始

| 你想做什么 | 打开 |
|---|---|
| 我还没写过 Lattice。 | [入门教程](文档/入门教程.md) |
| 我要查完整的词法、EBNF、优先级和运行语义。 | [Lattice 语法规则](文档/Lattice语法规则.md) |
| 我要运行解释器、双击应用或查看 C 源码。 | [解释器说明](解释器/README.md) |
| 我要打开浏览器，或写一个 `.scherm` 页面。 | [浏览器说明](浏览器/README.md) |
| 我想知道页面语言本身怎么用。 | [Schermtaal 页面语言](文档/Schermtaal页面语言.md) |
| 我要运行测试或了解覆盖范围。 | [测试说明](文档/测试说明.md) |
| 我想直接改写示例。 | [示例说明](示例/README.md) |

## 目录

```text
.
├── README.md
├── 文档/
│   ├── 入门教程.md
│   ├── Lattice语法规则.md
│   ├── Schermtaal页面语言.md
│   ├── 测试说明.md
│   └── 截图/
├── 解释器/
│   ├── README.md
│   └── C语言版/                  # 唯一 Lattice 解释器：源码、测试、可执行文件
│       ├── include/lattice.h
│       ├── src/
│       ├── tests/
│       ├── Makefile
│       ├── lattice-c            # 命令行 / REPL 可执行程序
│       └── Lattice-C.app        # 可双击的 macOS 应用包
├── 浏览器/
│   ├── README.md
│   ├── Makefile
│   ├── lattice-browser          # 浏览器可执行程序
│   ├── 源码/                     # main.rs、host.rs、gfx.rs、scherm.rs
│   ├── 页面/                     # 内置 Schermtaal 页面
│   └── tests/
└── 示例/
    ├── README.md
    ├── *.lat                    # 五个 Lattice 程序
    └── bericht.txt              # taalrondleiding 读取的文本
```

## 快速运行

```bash
# 构建 C 解释器、命令行和原生应用
make -C 解释器/C语言版

./解释器/C语言版/lattice-c                  # 终端 REPL（stdin 是管道时执行整段程序）
./解释器/C语言版/lattice-c example 1        # 运行内嵌的示例
./解释器/C语言版/lattice-c run 示例/taalrondleiding.lat
./解释器/C语言版/lattice-c eval 'toon "hallo " + tekst(21 * 2)'
```

在 Finder 中双击 `解释器/C语言版/Lattice-C.app` 可以打开原生应用：编辑源码，点“运行”“下一示例”“清空输出”或“语法说明”。应用默认载入内嵌的数独示例，五个示例和语法速查都编在可执行文件里。

构建并打开浏览器：

```bash
make -C 浏览器
./浏览器/lattice-browser                         # 打开窗口：lattice://werkbank
./浏览器/lattice-browser --blad scherm           # 打开页面语言说明
./浏览器/lattice-browser --dump --keys 'oplossen\n'   # 无窗口文本摘要
```

指定 `--out frame.ppm` 可以把页面直接渲染成 1080×720 的 PPM，不打开窗口。更多选项见 [浏览器说明](浏览器/README.md)。

## 语言一览

```lattice
domein cijfer = 1..9          # 声明取值域

variabele a in cijfer         # 模型变量，按声明顺序枚举
variabele b in cijfer
beperking a + b == 10
beperking a < b
beperking alle_verschillend(a, b)

oplossen {                    # 每个解执行一次块
  toon tekst(a) + "," + tekst(b)
}
toon "aantal=" + tekst(aantal)
```

除了约束模型，还可以使用可变变量和不可变绑定、`als` / `anders`、`zolang` 循环、带参数的递归 `functie`、从文件读文本的 `lees`、`toon` 输出和函数返回值 `geef`。关键字和标识符区分大小写；语言没有 `for`，计数循环写作 `stel` + `zolang`。

完整的词法规则、EBNF、运算符优先级、静态类型、作用域约束、求解快照和上限都在 [Lattice 语法规则](文档/Lattice语法规则.md) 中。

## 实现概览

- **解释器核心身份**：仓库只包含 C 语言版 Lattice 解释器，源码在 [`解释器/C语言版/src`](解释器/C语言版/src)。词法器、解析器、静态检查和求解器都使用 C11 标准库；没有宿主脚本、HTML、JavaScript、CSS、WebView 或第三方解释器库。
- **求解器**：变量按声明顺序枚举，域按升序；每一层用部分赋值做三值（真 / 假 / 未知）约束检查并剪枝。搜索上限、循环和递归上限都会报普通语言错误。
- **原生应用**：`Lattice-C.app` 的界面由 `src/app.c` 用 C 和 Objective-C runtime 的 C 接口直接构造 `NSWindow`、`NSTextView` 和按钮；没有 `.m` 源文件、Nib、网页外壳或 Shell 启动脚本。
- **浏览器**：`浏览器/lattice-browser` 是独立的原生窗口程序。窗口、RGBA 位图画布、CoreText 排版和 Schermtaal 的词法、解析、求值、布局由 [`浏览器/源码`](浏览器/源码) 实现。它不链接 WebView，不加载 HTML/CSS/JS。浏览器运行 Lattice 程序时通过 `lattice_run_source` C API 调用唯一的 C 解释器；源码里没有第二套 Lattice 解释器。
- **页面语言**：Schermtaal 是浏览器自己的页面描述语言，页面放在 [`浏览器/页面`](浏览器/页面)，编译时嵌入浏览器可执行文件。完整的页面语言规则见 [Schermtaal 页面语言](文档/Schermtaal页面语言.md)。

## 构建和测试

```bash
make -C 解释器/C语言版           # 生成 lattice-c 和 Lattice-C.app
make -C 浏览器                   # 生成 lattice-browser

bash 解释器/C语言版/tests/test.sh                     # 86 条
python3 解释器/C语言版/tests/test_interactions.py     # 195 条；需要普通终端环境
bash 浏览器/tests/test.sh                             # 43 条；会短暂打开浏览器窗口
```

C 版测试覆盖 CLI 参数、文件读取、非 TTY stdin、管道 REPL、真实伪终端（提示符、续行、空行提交、`.run`/`.quit`、EOF、Ctrl-C）、语言求值与报错、原生应用按钮和 LaunchServices 启动。浏览器测试覆盖内置页面、交互点击、页面语言求值、PPM 渲染和原生窗口启动。测试工具的作用和覆盖细节见 [测试说明](文档/测试说明.md)。

## 系统要求和边界

- 构建环境：macOS，系统 Clang、Rust 标准库和 AppKit。C 解释器本体使用 C11 标准库；原生窗口、应用和浏览器使用系统自带的 AppKit、CoreGraphics、CoreText。
- 解释器只面向整数有限域约束；没有浮点、集合、对象、优化目标或软约束。
- 求解是穷举加部分赋值剪枝，没有弧相容、传播或学习；每个 `oplossen` 块分别受候选赋值上限约束。
- 浏览器没有 HTML/CSS/JS 兼容层，也没有网络、标签页、开发工具、图片或动画；它是一个专用页面渲染和交互浏览器。
- 五个示例和四个页面分别编译进对应可执行文件，运行时不依赖仓库里的源文件；`lees` 是源程序显式调用的文件读取能力，它的相对路径基于进程当前工作目录。
