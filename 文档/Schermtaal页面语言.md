# Schermtaal 页面语言

Schermtaal（荷兰语“屏幕语言”，文件后缀 `.scherm`）是 Lattice 专用原生浏览器使用的一门**页面语言**：用来描述窗口里的页面，不是 Lattice 语言的语法糖，也不是 HTML/CSS/JS 的方言。它有自己的词法分析器、递归下降解析器、AST、值模型、表达式求值器、布局求解、绘制入口、点击区和浏览器，全部实现在 [`浏览器/源码/scherm.rs`](../浏览器/源码/scherm.rs)。所有内置页面在 [`浏览器/页面/`](../浏览器/页面/) 下，由 `include_str!` 编进名为 `lattice-browser` 的浏览器可执行文件。

- 语言实现：`浏览器/源码/scherm.rs`（`lex`、`parse_program`、`eval_page`、`schilder`、`pub mod browser`）
- 低层绘图：`浏览器/源码/gfx.rs` 的 `Canvas`（RGBA 位图；`fill`、`stroke`、`rounded`、`line`、`text`、`text_fit`）
- 内置页面：`浏览器/页面/werkbank.scherm`、`taal.scherm`、`scherm.scherm`、`help.scherm`
- 浏览器入口：`./浏览器/lattice-browser`（浏览器内的 `mod scherm::browser`）
- 解释器内核：浏览器里的 Werkbank 页面通过 C API 调用 [`解释器/C语言版`](../解释器/C语言版) 中的唯一 Lattice 解释器；Schermtaal 的页面求值器只属于浏览器。

它**不生成、不解析、不加载** HTML、CSS 或 JavaScript，也不使用 WebView。图形窗口经 FFI 调用 macOS 的 AppKit / CoreGraphics / CoreText；布局、控件树、文本排版规则、状态到页面的求值和点击区都由项目自己实现。

---

## 1. 一个完整的例子

```scherm
scherm "welkom" {
  titel = "Welkom — Lattice"
  breedte = 1080
  hoogte = 720
  achtergrond = #0e1013

  stel accent = #d8b34b
  stel breedte = blad.breedte

  vlak { links = 18 boven = 18 breedte = 40 hoogte = 40 ronding = 12 vulling = accent }

  kader {
    links = 18 boven = 78
    breedte = breedte - 36 hoogte = 180
    vulling = #17191d rand = #32363d ronding = 10
    titel = "HALLO · " + tekst(lengte(voorbeelden)) + " voorbeelden"
    titelkleur = accent

    tekst { links = 16 boven = 46 grootte = 18 gewicht = "vet" kleur = #f4e39a tekst = "Hallo, lezer." }
    tekst { links = 16 boven = 80 breedte = breedte - 70 omloop = waar tekst = "Deze pagina is een .scherm-bestand en wordt door de Schermtaal-renderer getekend." }

    voor i, vb in voorbeelden {
      tekst { links = 16 boven = 110 + i * 20 tekst = tekst(i + 1) + ". " + vb.naam }
    }
  }

  knop { links = 18 boven = 280 breedte = 150 hoogte = 34 vulling = accent label = "Werkbank" actie = "werkbank" }
}
```

这个文件可以直接运行：

```bash
./浏览器/lattice-browser welkom.scherm                # 打开原生窗口
./浏览器/lattice-browser welkom.scherm --out f.ppm    # 画成 1080×720 P6-PPM
./浏览器/lattice-browser welkom.scherm --dump         # 文本摘要
```

---

## 2. 词法

| 元素 | 写法 |
|---|---|
| 注释 | `// 行注释`、`/* 块注释 */` |
| 数字 | `42`、`3.14`（都是 f64） |
| 文本 | `"hallo"`，支持 `\n \t \r \" \\ \uXXXX \u{XXXX}`，允许跨行 |
| 颜色 | `#d8b34b` 或 `#abc`，产生 `Kleur` 值 |
| 布尔/空 | `waar`、`onwaar`、`niets` |
| 标识符 | Unicode 字母或 `_` 开头，后接字母、数字、`_`、组合符号 |
| 运算符 | `+ - * / % == != < <= > >= ( ) [ ] { } , . =` |
| 分隔 | 换行和 `;` 都只起分隔作用；不要求分号 |

字符串是表达式，不是模板字符串；动态文本用 `+` 拼接或 `tekst(x)` 转字符串。

---

## 3. 程序结构

一个文件只有一个页面：

```scherm
scherm "sleutel" {
  ...regels...
}
```

页面块的顶层可以有任意条语句：

- 属性：`naam = 表达式`（根节点的 `breedte`、`hoogte`、`achtergrond` 会被使用；`titel` 可作元数据）
- `stel naam = 表达式` / `laat naam = 表达式` 绑定变量
- `als 条件 { … } anders { … }`，支持 `anders als`
- `voor naam in 表达式 { … }`；`voor index, naam in 表达式 { … }`（`index` 从 0 开始）
- 控件：`kader`、`vlak`、`tekst`、`lijn`、`knop`，后面可以跟一个可选的字符串标签，再跟 `{ … }`

### 作用域与 `stel`

`stel` 和 `laat` 的当前实现相同：若外层已有同名变量就更新它，否则把名字声明在当前块。

```scherm
stel titel = "A"
als staat.fout {
  stel titel = titel + " · fout"   // 更新外层 titel
}
```

`als`、`voor` 和控件块各自开一个子作用域；子作用域结束后，新声明的名字消失。`stel` 更新外层已有变量这个规则让页面可以按状态补丁式拼装字符串。

**没有用户自定义函数**；括号调用只用于第 5 节的内建函数。没有 `zolang` / `terugkeer`；页面求值每次都是从头到尾执行一遍。

---

## 4. 表达式

字面量：数字、字符串、颜色、`waar` / `onwaar` / `niets`、列表 `[1, 2, 3]`。

优先级从低到高：

| 级别 | 运算符 | 结合性 |
|---|---|---|
| 1 | `of` | 左 |
| 2 | `en` | 左（短路） |
| 3 | `== != < <= > >=` | 左 |
| 4 | `+ -` | 左 |
| 5 | `* / %` | 左 |
| 6 | 一元 `-`、`niet` | 右 |
| 7 | `.veld`、`(...)`、`[...]` 后缀 | 左 |

语义要点：

- `+`：两个数字相加；有任意一边是文本时做字符串拼接（另一边自动 `naar_tekst`）；两个列表拼接。
- `- * / %`：只接受数字；`/` 和 `%` 除零会给出求值错误。
- 比较：数字和数字、文本和文本可比较大小；`==` / `!=` 可用于任何 `Waarde`。
- `en`、`of` 只接受布尔值并短路；`als` 的条件也必须是布尔值。
- `a.b`：从 `Ding`（对象）读字段；`lijst.lengte` / `tekst.lengte` 也可读长度。
- `a[i]`：列表索引或文本索引（字符，从 0 开始；越界是求值错误）。
- 未知名字、字段或函数会产生 `Scherm-fout [regel N]: …`。

### 内建函数

| 函数 | 说明 |
|---|---|
| `tekst(x)` | 按显示形式转成文本：整数不带 `.0`，布尔变为 `waar`/`onwaar`，颜色变为 `#rrggbb`，列表用空格连接 |
| `lengte(x)` | 文本字符数、列表元素数或对象字段数 |
| `getal(s)` | 解析数字文本（也接受数字原样返回） |
| `rond(x)` / `vloer(x)` / `plafond(x)` / `abs(x)`（或 `absoluut(x)`） | 数值取整与绝对值 |
| `min(a, b, …)` / `max(a, b, …)` | 至少两个数字的极值 |
| `bevat(tekst, deel)` / `bevat(lijst, waarde)` | 包含判断 |
| `begint_met(s, p)` / `eindigt_met(s, p)` | 前后缀判断 |
| `regels(s)` | 按 `\n` 拆成文本列表 |
| `bereik(n)` / `bereik(van, tot)` | 左闭右开的整数列表（从 0 或 `van` 起，上限 100000） |
| `wijs(lijst_of_tekst, start, aantal)` | 切片（超界自动截断） |
| `samenvoegen(lijst, scheiding)` | 把列表元素用 `scheiding` 连接成文本 |
| `kleur("#rrggbb")` | 把十六进制文本转为颜色值 |

---

## 5. 控件与属性

所有控件共享的几何/样式属性：

| 属性 | 类型 | 说明 |
|---|---|---|
| `links`、`boven` | 数字 | 相对父控件左上角的偏移，默认 0 |
| `breedte`、`hoogte` | 数字 | 像素尺寸；`tekst` 可以省略 `breedte` 表示不裁剪 |
| `vulling` | 颜色 | 填充色（`kader`/`vlak`/`knop`） |
| `rand` | 颜色 | 1px 边框；与 `vulling` 一起画 |
| `ronding` | 数字 | 圆角半径（0 表示直角） |
| `zichtbaar` | 布尔 | 默认 `waar`；假则不画，也不登记点击区 |
| `actie` | 文本/数字 | 注册点击区；点击后浏览器把它当命令行执行，如 `"oplossen"`、`"voorbeeld 3"`、`"blad taal"` |

### `kader` —— 卡片

在共用属性之外：

| 属性 | 默认 | 说明 |
|---|---|---|
| `titel` | 无 | 顶部标题文本 |
| `titelkleur` / `titelgrootte` | 沿用 `streep` / 11 | 标题样式 |
| `titel_links` / `titel_boven` | 16 / 13 | 标题相对卡片的位置 |
| `scheiding` | `waar` | 绘制标题下的横线 |
| `scheidingskleur` | `rand` | 横线颜色 |
| `streep` | 无 | 左边缘 3px 强调条颜色 |

### `tekst`

| 属性 | 默认 | 说明 |
|---|---|---|
| `tekst` | `""` | 文本内容；可传数字/布尔/颜色，会按显示形式转换 |
| `grootte` | 11.5 | 字号（像素） |
| `kleur` | 浅色 | 文本颜色 |
| `gewicht` | 普通 | `"vet"` 使用粗体字面 |
| `uitlijnen` | `"links"` | `"links"`、`"rechts"` 或 `"midden"` |
| `omloop` | 含 `\n` 时为真 | 按 `breedte` 自动换行；行高 = `grootte * 1.45` |

文本内容含 `\n` 时无论 `omloop` 与否都按多行画。未开启 `omloop` 且给了 `breedte` 时，超宽文本用 `Canvas::text_fit` 按字符裁掉。换行优先在空格处断开；没有空格的连续串按字符断开。

### `vlak` / `lijn` / `knop`

- `vlak`：就是没有标题的 `kader`，用 `vulling`、`rand`、`ronding`。
- `lijn`：从 `(links, boven)` 画到 `(links + breedte, boven + hoogte)`，颜色由 `kleur` 决定。
- `knop`：圆角盒子 + 居中 `label`（或 `tekst`）；共用 `vulling`、`rand`、`ronding`、`kleur`、`grootte`、`gewicht`。点击行为来自 `actie`，没有内置的回调函数。

子控件的坐标都相对父控件的左上角。控件按声明顺序后画覆盖先画；父控件先画，子控件后画。

### 点击区（`Raakvlak`）

任何带 `actie` 的控件都会在绘制后登记一个矩形点击区：

- 有 `hoogte` 就用它；没有 `hoogte` 的 `tekst` 用 `grootte * 1.5` 的高度；
- 必须同时有正的 `breedte` 才会登记；
- 浏览器从**最后绘制的**区域开始逆序命中，因此浮层/后画的按钮会先被选中；
- 命中的 `actie` 按命令行同样的规则执行。

---

## 6. 宿主上下文

页面每帧针对当前状态求值。可以使用的名字：

### `blad` —— 浏览器

| 字段 | 类型 | 含义 |
|---|---|---|
| `sleutel` | 文本 | 当前页面 key，如 `werkbank` |
| `titel` | 文本 | 页面标题（内置表里的标题） |
| `adres` | 文本 | `lattice://` + `sleutel` |
| `nummer` / `aantal` | 数字 | 当前页序号（1 起） / 总页数 |
| `breedte` / `hoogte` | 数字 | 当前画布像素尺寸 |
| `modus` | 文本 | `"normaal"` 或 `"bewerken"` |
| `invoer` | 文本 | 底部命令行当前内容 |
| `bewerk` / `bewerk_regels` | 文本 / 文本列表 | 编辑缓冲及其按 `\n` 拆分的行 |
| `kan_terug` / `kan_vooruit` | 布尔 | 历史栈可后退/前进 |
| `bladen` | 列表 | 每个元素有 `sleutel`、`titel`、`nummer`、`aktief` |

### `staat` —— 工作台状态

| 字段 | 类型 | 含义 |
|---|---|---|
| `bron`、`bron_naam` | 文本 | 当前 `.lat` 源码和文件名 |
| `bron_regels` | 文本列表 | 源码按 `\n` 拆开的行 |
| `uitvoer`、`uitvoer_regels` | 文本 / 文本列表 | 最近一次 `oplossen` 的输出 |
| `oplossingsregels` | 文本列表 | 解矩阵的前若干条显示行 |
| `oplossingen`、`toewijzingen` | 数字 | 解数与赋值次数 |
| `gedraaid` | 布尔 | 是否执行过 `oplossen` |
| `fout` | 布尔 | 是否有语言错误 |
| `fout_regel` / `fout_melding` | 数字 / 文本 | 错误行（无错误为 0） / 错误消息（无错误为空） |
| `gekozen` | 数字 | 当前选中的内置示例下标（0 起） |
| `status` | 文本 | `GEREED` / `OPGELOST` / `LEEG` / `FOUT` |
| `bericht` | 文本 | 命令反馈 |

### 其它全局名字

| 名字 | 结构 |
|---|---|
| `voorbeelden` | 列表；元素 `nummer`（1 起）、`naam`、`omschrijving`、`gekozen` |
| `grammatica` | 列表；元素 `label`、`onderdelen`（文本列表） |
| `hulp` | 列表；元素 `label`、`tekst` |
| `merk` | `naam`、`onder`、`voet`、`runtime`、`hint`（来自 `Ui` 的品牌/页脚文本） |

---

## 7. 渲染管线

```text
.scherm 源码
  → lex()：（Tok, 行号）
  → parse_program()：Program { naam, Blok }
  → eval_page()：用 basis（staat/blad/…）把 Blok 求值成 Knoop 控件树
  → schilder()：把相对坐标解析成绝对框，逐控件调用 gfx::Canvas
  → Canvas（RGBA 位图）
  → NSImage／NSWindow（窗口）  或  write_ppm()（P6-PPM）
```

- **AST/求值**：`Regel::{Stel, Prop, Knoop, Als, Voor}`，`Term` 覆盖字面量、名字、成员、索引、调用、列表、一元/二元表达式。
- **布局**：没有 CSS 级联或流式排版；`links/boven/breedte/hoogte` 由表达式求值为像素，子控件相对父控件。控件本身不裁剪子内容。
- **绘制入口**：`schilder(canvas, knoop) -> Tekening { zones }`。`Schilder` 实现 `kader`、`vlak`、`tekst`、`lijn`、`knop` 的绘制并记录 `Raakvlak`。
- **字形**：由 `gfx::Canvas::text` 经 CoreText 把字符栅格化到同一 RGBA 位图；当然窗口和位图上下文来自 AppKit/CoreGraphics。
- **导出**：`./浏览器/lattice-browser --out frame.ppm` 走同一个 `schilder()`，写 P6-PPM（默认 1080×720）。
- **错误**：解析/求值错误在窗口中显示 `SCHERM-FOUT` 面板，内容是 `Scherm-fout [regel N]: …`；`--dump` 时把错误写到 stderr 并退出 1。

---

## 8. Schermbrowser 与命令行

```bash
./浏览器/lattice-browser                          # 打开窗口：lattice://werkbank
./浏览器/lattice-browser --blad taal              # 选择内置 blad：werkbank / taal / scherm / help
./浏览器/lattice-browser --voorbeeld 3            # 预载内置 Lattice 示例 3
./浏览器/lattice-browser page.scherm              # 打开任意外部 .scherm 页面（插入为第 1 个 blad）
./浏览器/lattice-browser --out frame.ppm          # 不打开窗口，导出一帧
./浏览器/lattice-browser --out frame.ppm --keys 'voorbeeld 2\noplossen\n'
./浏览器/lattice-browser --dump                   # 当前页面文本摘要（一控件一行，带 [actie: …]）
./浏览器/lattice-browser --dump --keys 'taal\n'   # 按脚本按键后再摘要
./浏览器/lattice-browser --dump --klik 300,84     # 先画一帧，再在该像素位置模拟左键点击
./浏览器/lattice-browser --width 1200 --height 800
./浏览器/lattice-browser --lijst                  # 列出内置 blad
```

`--width/--height` 的默认值是 1080×720，低于 640×420 会被提到 640×420。页面用 `blad.breedte` / `blad.hoogte` 得到实际尺寸。

### 命令行（底部输入行）

| 命令 | 行为 |
|---|---|
| `oplossen` | 运行当前 Lattice 源码 |
| `voorbeeld N` / 单独数字 `N` | 载入内置示例 1–5 |
| `wissen` | 清空源码、输出和解 |
| `bewerken` | 进入源码编辑覆盖层；`Esc` 保存，`Enter` 换行，`Backspace` 删除，`Tab` 插两个空格 |
| `help` / `taal` / `scherm` / `werkbank` | 切换到帮助 / 语料参考 / 前端语言 / 工作台页面 |
| `terug` / `vooruit` | 浏览器历史后退 / 前进 |
| `volgende` | 下一个内置页面 |
| `blad <naam>` | 按 key 打开页面 |
| `afsluiten` | 关闭窗口 |

按键：`Enter` 执行命令行，`Esc` 清空输入，`Backspace` 删除一个字符，`Tab` 插入两个空格，`Ctrl-C`/`Ctrl-Q` 关闭窗口（`Key::Quit`）。

鼠标：`gfx.rs` 的窗口循环把 `LeftMouseDown`（NSEvent type 1）转成 `Key::Klik(x, y)`（左上角为原点），Schermbrowser 命中上一帧的 `Raakvlak` 并执行 `actie`。旧图形 Werkbank 收到点击后会忽略。

`--keys` 的转义语言：`\n` = Enter，`\b` = Backspace，`\t` = Tab，`\e` = Escape，`\\` = 反斜杠。其它字符按 `Key::Char` 发送。`--klik X,Y` 在第一次绘制后向点击路径发送 `Key::Klik(X, Y)`（画布左上角为原点）。`--dump` 仍依赖当前页面的求值结果。

---

## 9. 添加页面

1. 写一个 `scherm "mijnpagina" { … }` 文件，可以放到任意路径并用 `./浏览器/lattice-browser pad.scherm` 打开，也可以用 `include_str!` 加进 `ingebouwde_bladen()`。
2. 内置页面表在 `浏览器/源码/scherm.rs` 的 `ingebouwde_bladen()`：`(sleutel, titel, include_str!(...))`。它们的 `titel` 用于窗口标题和 `blad.titel`；根节点里的 `titel` 属性目前只是元数据。
3. `actie = "blad <sleutel>"` 可以让任意有 `breedte` 的控件可点击跳转。
4. `--dump` 可以快速确认控件文本和点击区；`--out` 可以直接看渲染结果（PPM 可用系统 `sips` 转 PNG）。

页面目前只能使用第 6 节的宿主上下文；没有新的宿主 API 就没有新的数据源。改内置页面后在仓库根运行 `make -C 浏览器` 重新构建（`include_str!` 是编译期嵌入）。

---

## 10. 当前边界

- 无用户函数、无模块/引入；一个文件一个页面；没有对象字面量。
- 布局是绝对坐标加表达式，没有弹性容器、网格或自动文本收缩（除 `text_fit` 裁剪）。
- 无裁剪容器；部分重叠/溢出需页面自己控制坐标。
- 无图片、动画、过渡、hover/focus、本机文件对话框；点击只有左键。
- 文本换行是项目自己的规则（宽度测量用 CoreText，换行逻辑在 `wrap_tekst`）；不是浏览器引擎的 CJK/双向文本排版实现。
- 窗口/字形栅格化依赖 macOS 的 AppKit / CoreGraphics / CoreText；项目自己的是语言、AST、求值、布局、控件树、位图绘制与浏览器，而不是操作系统窗口服务。
- `.scherm` 页面每帧重新解析求值（1080×720 的短页面足够快）；没有缓存或增量更新。
