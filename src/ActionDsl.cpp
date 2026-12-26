#include "ActionDsl.h"

#include <QRegularExpression>
#include <QStringList>

namespace {

bool isNumber(const QString &s, double *out = nullptr)
{
    bool ok = false;
    const double v = s.toDouble(&ok);
    if (ok && out)
        *out = v;
    return ok;
}

// 去掉行首的常见 markdown / 列表前缀
QString stripLineDecorations(QString line)
{
    line = line.trimmed();
    while (line.startsWith(QLatin1Char('>')))
        line = line.mid(1).trimmed();
    static const QRegularExpression listPrefix(QStringLiteral("^\\s*(?:[-*•]|\\d+[.、)])\\s+"));
    line.remove(listPrefix);
    if (line.startsWith(QLatin1Char('`')) && line.endsWith(QLatin1Char('`')) && line.size() > 2)
        line = line.mid(1, line.size() - 2).trimmed();
    return line.trimmed();
}

// 把一行切分为 token（支持双引号/单引号包裹的整段）
QStringList tokenize(const QString &s)
{
    QStringList out;
    int i = 0;
    const int n = s.size();
    while (i < n) {
        while (i < n && s.at(i).isSpace())
            ++i;
        if (i >= n)
            break;
        const QChar q = s.at(i);
        // 真实视觉模型经常输出中文弯引号 “…” / ‘…’，和 ASCII 引号一样当作文本定界符处理
        if (q == QLatin1Char('"') || q == QLatin1Char('\'') || q == QChar(0x201C) || q == QChar(0x2018)) {
            const QChar closeQ = q == QChar(0x201C) ? QChar(0x201D)
                                : q == QChar(0x2018) ? QChar(0x2019)
                                                     : q;
            const int start = i + 1;
            int j = start;
            QString token;
            while (j < n) {
                if (s.at(j) == QLatin1Char('\\') && j + 1 < n) {
                    token.append(s.at(j + 1));
                    j += 2;
                    continue;
                }
                if (s.at(j) == closeQ)
                    break;
                token.append(s.at(j));
                ++j;
            }
            out.append(token);
            i = (j < n) ? j + 1 : n;
        } else {
            const int start = i;
            while (i < n && !s.at(i).isSpace())
                ++i;
            out.append(s.mid(start, i - start));
        }
    }
    return out;
}

// 取 verb 之后的所有文本（保留引号内的空格）；去掉最外层成对引号。
QString tailText(const QString &line, const QString &verb)
{
    QString rest = line.mid(verb.size()).trimmed();
    if (rest.size() >= 2 &&
        ((rest.startsWith(QLatin1Char('"')) && rest.endsWith(QLatin1Char('"'))) ||
         (rest.startsWith(QLatin1Char('\'')) && rest.endsWith(QLatin1Char('\''))) ||
         (rest.startsWith(QStringLiteral("“")) && rest.endsWith(QStringLiteral("”"))))) {
        rest = rest.mid(1, rest.size() - 2);
    }
    return rest;
}

bool parseTtl(const QString &v, int *ms)
{
    QString s = v.trimmed().toLower();
    if (s.endsWith(QLatin1String("ms"))) {
        s.chop(2);
        bool ok = false;
        const int n = s.toInt(&ok);
        if (ok) {
            *ms = qBound(100, n, 60000);
            return true;
        }
    }
    if (s.endsWith(QLatin1Char('s'))) {
        s.chop(1);
        bool ok = false;
        const double sec = s.toDouble(&ok);
        if (ok) {
            *ms = qBound(100, int(sec * 1000), 60000);
            return true;
        }
    }
    bool ok = false;
    const int n = s.toInt(&ok);
    if (ok) {
        *ms = qBound(100, n, 60000);
        return true;
    }
    return false;
}

// 解析 overlay 选项 token：color=red width=5 ttl=60000 angle=30
void applyOption(const QString &tok, ActionCommand *c)
{
    const int eq = tok.indexOf(QLatin1Char('='));
    if (eq <= 0)
        return;
    const QString k = tok.left(eq).trimmed().toLower();
    const QString v = tok.mid(eq + 1).trimmed();
    if (k == QLatin1String("color") || k == QLatin1String("colour"))
        c->color = v.toLower();
    else if (k == QLatin1String("width")) {
        bool ok = false;
        const int w = v.toInt(&ok);
        if (ok)
            c->width = qBound(1, w, 40);
    } else if (k == QLatin1String("ttl")) {
        int ms = 0;
        if (parseTtl(v, &ms))
            c->ttlMs = ms;
    } else if (k == QLatin1String("angle")) {
        bool ok = false;
        const double a = v.toDouble(&ok);
        if (ok)
            c->angle = a;
    } else if (k == QLatin1String("bg")) {
        const QString b = v.toLower();
        if (b == QLatin1String("off") || b == QLatin1String("false") || b == QLatin1String("0") ||
            b == QLatin1String("none") || b == QLatin1String("no"))
            c->bg = false;
        else if (b == QLatin1String("on") || b == QLatin1String("true") || b == QLatin1String("1") ||
                 b == QLatin1String("yes"))
            c->bg = true;
    } else if (k == QLatin1String("size") || k == QLatin1String("font")) {
        bool ok = false;
        const int s = v.toInt(&ok);
        if (ok)
            c->fontSize = qBound(10, s, 96);
    } else if (k == QLatin1String("align")) {
        const QString a = v.toLower();
        if (a == QLatin1String("left") || a == QLatin1String("center") || a == QLatin1String("right"))
            c->align = a;
    }
}

} // namespace

bool ActionCommand::isOverlay() const
{
    static const QStringList verbs{QStringLiteral("circle"), QStringLiteral("ellipse"), QStringLiteral("pen"),
                                   QStringLiteral("marker"), QStringLiteral("stroke"), QStringLiteral("label"),
                                   QStringLiteral("caption"), QStringLiteral("clear")};
    return verbs.contains(verb);
}

bool ActionCommand::isTerminal() const
{
    return verb == QLatin1String("done") || verb == QLatin1String("escalate");
}

bool ActionCommand::isInput() const
{
    static const QStringList verbs{QStringLiteral("move"), QStringLiteral("click"), QStringLiteral("double_click"),
                                   QStringLiteral("right_click"), QStringLiteral("drag"), QStringLiteral("scroll"),
                                   QStringLiteral("type"), QStringLiteral("press"), QStringLiteral("hotkey"),
                                   QStringLiteral("open_app"), QStringLiteral("open_url"), QStringLiteral("wait")};
    return verbs.contains(verb);
}

QString ActionCommand::describe() const
{
    if (!error.isEmpty())
        return QStringLiteral("%1 (error: %2)").arg(verb, error);
    if (verb == QLatin1String("click") || verb == QLatin1String("move"))
        return QStringLiteral("%1 %2 %3%4")
            .arg(verb)
            .arg(x)
            .arg(y)
            .arg(button != QLatin1String("left") ? QLatin1Char(' ') + button : QString());
    if (verb == QLatin1String("drag"))
        return QStringLiteral("drag %1 %2 %3 %4").arg(x1).arg(y1).arg(x2).arg(y2);
    if (verb == QLatin1String("scroll"))
        return QStringLiteral("scroll %1 %2 %3 %4").arg(x).arg(y).arg(dx).arg(dy);
    if (verb == QLatin1String("circle"))
        return QStringLiteral("circle %1 %2 r=%3").arg(cx).arg(cy).arg(r);
    if (verb == QLatin1String("ellipse"))
        return QStringLiteral("ellipse %1 %2 rx=%3 ry=%4").arg(cx).arg(cy).arg(rx).arg(ry);
    if (verb == QLatin1String("pen") || verb == QLatin1String("marker"))
        return QStringLiteral("%1 %2 个点").arg(verb).arg(points.size());
    if (!text.isEmpty())
        return QStringLiteral("%1 \"%2\"").arg(verb, text);
    if (!keys.isEmpty())
        return QStringLiteral("%1 %2").arg(verb, keys.join(QLatin1Char('+')));
    return verb;
}

namespace ActionDsl {

bool parseLine(const QString &rawLine, ActionCommand *out)
{
    if (!out)
        return false;
    ActionCommand cmd;
    cmd.raw = rawLine.trimmed();
    cmd.valid = false;
    *out = cmd;

    // reject：填好错误信息、把（可能已解析了一部分的）命令交还给调用方
    auto reject = [&](const QString &why) -> bool {
        cmd.valid = false;
        cmd.error = why;
        *out = cmd;
        return false;
    };
    auto accept = [&]() -> bool {
        cmd.valid = true;
        *out = cmd;
        return true;
    };

    const QString rawTrim = cmd.raw;
    if (rawTrim.isEmpty() || rawTrim.startsWith(QLatin1Char('#')) || rawTrim.startsWith(QStringLiteral("```")))
        return reject(QStringLiteral("注释/空行"));

    const QString line = stripLineDecorations(rawTrim);
    if (line.isEmpty())
        return reject(QStringLiteral("空行"));

    const int sp = line.indexOf(QRegularExpression(QStringLiteral("\\s")));
    const QString verb = (sp < 0 ? line : line.left(sp)).toLower();
    const QString rest = (sp < 0 ? QString() : line.mid(sp + 1)).trimmed();
    cmd.verb = verb;

    // ---------- 纯文本动词 ----------
    if (verb == QLatin1String("say") || verb == QLatin1String("reply") || verb == QLatin1String("speak") ||
        verb == QLatin1String("done") || verb == QLatin1String("escalate")) {
        cmd.text = tailText(line, verb);
        if (cmd.text.isEmpty())
            return reject(QStringLiteral("%1 需要一段文本").arg(verb));
        return accept();
    }
    if (verb == QLatin1String("type") || verb == QLatin1String("open_app") || verb == QLatin1String("open_url") ||
        verb == QLatin1String("caption") || verb == QLatin1String("popup") || verb == QLatin1String("subtitle")) {
        cmd.text = tailText(line, verb);
        if (cmd.text.isEmpty())
            return reject(QStringLiteral("%1 需要参数").arg(verb));
        if (verb == QLatin1String("popup") || verb == QLatin1String("subtitle"))
            cmd.verb = QStringLiteral("caption");
        return accept();
    }

    const QStringList toks = tokenize(rest);
    const int n = toks.size();
    auto need = [&](int count) { return n >= count; };

    if (verb == QLatin1String("noop") || verb == QLatin1String("clear"))
        return accept();

    if (verb == QLatin1String("wait")) {
        if (!need(1) || !isNumber(toks.at(0), &cmd.ms))
            return reject(QStringLiteral("wait 需要毫秒数"));
        cmd.ms = qBound(0.0, cmd.ms, 10000.0);
        return accept();
    }

    if (verb == QLatin1String("press") || verb == QLatin1String("hotkey")) {
        if (!need(1))
            return reject(QStringLiteral("%1 需要键名").arg(verb));
        for (const QString &t : toks)
            for (const QString &p : t.split(QLatin1Char('+'), Qt::SkipEmptyParts))
                cmd.keys.append(p.trimmed());
        if (cmd.keys.isEmpty())
            return reject(QStringLiteral("%1 键名为空").arg(verb));
        return accept();
    }

    if (verb == QLatin1String("click") || verb == QLatin1String("double_click") || verb == QLatin1String("right_click") ||
        verb == QLatin1String("move")) {
        if (!need(2) || !isNumber(toks.at(0), &cmd.x) || !isNumber(toks.at(1), &cmd.y))
            return reject(QStringLiteral("%1 需要 X Y").arg(verb));
        if (verb == QLatin1String("click") && n >= 3) {
            const QString b = toks.at(2).toLower();
            if (b == QLatin1String("left") || b == QLatin1String("right") || b == QLatin1String("middle"))
                cmd.button = b;
        }
        if (verb == QLatin1String("double_click")) {
            cmd.verb = QStringLiteral("click");
            cmd.count = 2;
        } else if (verb == QLatin1String("right_click")) {
            cmd.verb = QStringLiteral("click");
            cmd.button = QStringLiteral("right");
        }
        return accept();
    }

    if (verb == QLatin1String("drag")) {
        if (!need(4) || !isNumber(toks.at(0), &cmd.x1) || !isNumber(toks.at(1), &cmd.y1) ||
            !isNumber(toks.at(2), &cmd.x2) || !isNumber(toks.at(3), &cmd.y2))
            return reject(QStringLiteral("drag 需要 X1 Y1 X2 Y2"));
        return accept();
    }

    if (verb == QLatin1String("scroll")) {
        if (!need(4) || !isNumber(toks.at(0), &cmd.x) || !isNumber(toks.at(1), &cmd.y) ||
            !isNumber(toks.at(2), &cmd.dx) || !isNumber(toks.at(3), &cmd.dy))
            return reject(QStringLiteral("scroll 需要 X Y DX DY"));
        return accept();
    }

    if (verb == QLatin1String("circle")) {
        if (!need(3) || !isNumber(toks.at(0), &cmd.cx) || !isNumber(toks.at(1), &cmd.cy) ||
            !isNumber(toks.at(2), &cmd.r))
            return reject(QStringLiteral("circle 需要 CX CY R"));
        for (int i = 3; i < n; ++i)
            applyOption(toks.at(i), &cmd);
        return accept();
    }

    if (verb == QLatin1String("ellipse")) {
        if (!need(4) || !isNumber(toks.at(0), &cmd.cx) || !isNumber(toks.at(1), &cmd.cy) ||
            !isNumber(toks.at(2), &cmd.rx) || !isNumber(toks.at(3), &cmd.ry))
            return reject(QStringLiteral("ellipse 需要 CX CY RX RY"));
        for (int i = 4; i < n; ++i) {
            double a = 0;
            if (isNumber(toks.at(i), &a))
                cmd.angle = a; // 第一个裸数字视为旋转角
            else
                applyOption(toks.at(i), &cmd);
        }
        return accept();
    }

    if (verb == QLatin1String("pen") || verb == QLatin1String("marker") || verb == QLatin1String("stroke") ||
        verb == QLatin1String("line") || verb == QLatin1String("underline")) {
        int i = 0;
        while (i + 1 < n && isNumber(toks.at(i)) && isNumber(toks.at(i + 1))) {
            cmd.points.append(QPointF(toks.at(i).toDouble(), toks.at(i + 1).toDouble()));
            i += 2;
        }
        if (cmd.points.size() < 2)
            return reject(QStringLiteral("%1 需要至少 2 个点").arg(verb));
        for (; i < n; ++i)
            applyOption(toks.at(i), &cmd);
        if (verb == QLatin1String("marker")) {
            if (cmd.width <= 5)
                cmd.width = 18;
            if (cmd.color.isEmpty())
                cmd.color = QStringLiteral("amber");
        }
        // stroke / line / underline 都是 pen 的别名（MiniSkydive 里 stroke 是画布内拖拽笔迹；
        // 这里统一走屏幕叠加层手绘曲线，underline 只是语义化别名，2 个点时就是一条直线）
        if (verb == QLatin1String("stroke") || verb == QLatin1String("line") || verb == QLatin1String("underline"))
            cmd.verb = QStringLiteral("pen");
        return accept();
    }

    if (verb == QLatin1String("label")) {
        if (!need(3) || !isNumber(toks.at(0), &cmd.x) || !isNumber(toks.at(1), &cmd.y))
            return reject(QStringLiteral("label 需要 X Y \"文本\""));
        cmd.text = toks.at(2);
        for (int i = 3; i < n; ++i)
            applyOption(toks.at(i), &cmd);
        return accept();
    }

    return reject(QStringLiteral("未知命令：%1").arg(verb));
}

QList<ActionCommand> parseBlock(const QString &text)
{
    QList<ActionCommand> out;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &ln : lines) {
        if (ln.trimmed().isEmpty())
            continue;
        ActionCommand c;
        if (parseLine(ln, &c))
            out.append(c);
    }
    return out;
}

QString promptText()
{
    return QStringLiteral(
        "你是 VoiceChat 的 computer-use 执行器（动作 DSL 参考开源项目 MiniSkydive / Skydive）。\n"
        "每轮你会看到一张最新屏幕截图（本步消息会写明截图分辨率 W×H，通常是 1280×720），"
        "用「一行一条命令」操控鼠标键盘，或者在屏幕上画圈/写字/划线做批注。\n"
        "\n【坐标与定位（最重要）】\n"
        "1. 所有坐标/半径/字号都用「本步截图的像素」：左上角 (0,0)，右下角 (W-1,H-1)，单位就是截图像素；"
        "严禁归一化成 0..1000，严禁用百分比或相对位置。\n"
        "2. 点击必须落在目标视觉中心：图标看图形本身的中心（不是旁边的文字说明或角标），按钮/输入框看矩形中心。"
        "先目测目标包围框，再取中点并输出整数像素；图标很小或任务栏很密时先读清行列边界，"
        "可先 circle 圈出并用 label 标明，下一张截图核对后再 click，不要凭印象乱点。\n"
        "3. 上一张截图上的红色十字/圆环 = 上一步指针动作实际落点。若没点中，对照十字与目标中心的像素偏差"
        "修正坐标后再点，不要原样重复；若已命中再继续下一步。\n"
        "\n【输出规则】\n"
        "4. 只输出命令行本身：不要解释、不要 Markdown 代码块、不要 JSON、不要编号。\n"
        "5. 通常每轮只做一个输入动作，等下一张截图再决定；纯批注（circle/ellipse/pen/marker/label/caption）"
        "可在一轮里连续输出多条，一条一行。同一目标已经画过圈/写过 label 就不要再重复发同一条批注，"
        "直接进行下一步 click/type 或 done；不要为了“确认”反复补写同一个标签。\n"
        "6. 完成后输出 done \"一句话总结\"；需要人接管或无法继续时输出 escalate \"原因\"。\n"
        "\n【可用命令】\n"
        "  say \"对用户说的话（会被朗读）\"\n"
        "  click X Y [left|right|middle]    双击用 double_click X Y，右键 right_click X Y\n"
        "  move X Y\n"
        "  drag X1 Y1 X2 Y2\n"
        "  scroll X Y DX DY                单位像素；DY>0 向下滚，DY<0 向上滚\n"
        "  type \"文本\"                     以 Unicode 注入输入（支持中文）\n"
        "  press KEY                        如 press enter / press esc / press tab\n"
        "  hotkey KEY+KEY                   如 hotkey ctrl+s / hotkey ctrl+c\n"
        "  open_app \"记事本\"                打开应用（支持 记事本/计算器/画图/资源管理器/cmd/设置 等别名）\n"
        "  open_url \"https://...\"\n"
        "  wait MS                         等待 0..10000ms（屏幕发生明显变化会提前结束）；页面加载/动画等待 300..1500 即可，别一味长时间干等\n"
        "\n【批注命令（零点击、不抢鼠标，可一轮多条；color/width/ttl 可省略，ttl 默认 60000ms）】\n"
        "  circle CX CY R [color=red] [width=5] [ttl=60000]                 圆/方形图标：圆心=图标中心，R≈图标半宽+8..14px，不要过大或过小\n"
        "  ellipse CX CY RX RY [angle=0] [color=red] [width=5]             矩形/宽目标（按钮、文字词组、输入框、卡片、列表项）默认用椭圆：拟合包围框并外扩 6..12px，RX≈半宽+8，RY≈半高+8；斜着圈长句用 angle\n"
        "  pen X1 Y1 X2 Y2 ... [color=red] [width=5]                       手绘曲线/直线（至少 2 点，3~6 点成平滑曲线）；下划线/划线用 2 点并放在文字下方 3~6px；也可写 line / underline / stroke\n"
        "  marker X1 Y1 X2 Y2 ... [color=amber] [width=18]                 半透明荧光笔高亮/粗下划线：横跨整段文字或标题，width 14..28，可多段\n"
        "  label X Y \"文字\" [color=white] [bg=on|off] [size=20] [align=center|left|right] [ttl=...]  文字标签：锚点 (X,Y)，默认框居中显示在锚点上方；bg=off 去掉深色底板；size 调字号(10..96)；align=left/right 让左/右边缘对齐 X；长文字自动换行并避让屏幕边缘\n"
        "  caption \"字幕\" [ttl=...]          屏幕底部字幕（自动换行）\n"
        "  clear                             清除全部批注\n"
        "  done \"总结\"                      结束任务\n"
        "  escalate \"原因\"\n"
        "\n【示例（假设本步截图是 1280×720；实际以本步消息写明的分辨率为准）：标注一个图标并在下方划线】\n"
        "  circle 640 360 36 color=red width=5\n"
        "  label 640 318 \"目标图标\" color=yellow bg=off size=22\n"
        "  pen 604 404 676 404 color=red width=4\n"
        "【示例：圈出一段文字并高亮】\n"
        "  ellipse 640 420 180 26 color=blue width=5\n"
        "  marker 470 420 810 420 color=amber width=20\n"
        "\n颜色可用：red green blue yellow orange violet white coral rose amber gold sky mint ink（也可用 #RRGGBB）。\n");
}

} // namespace ActionDsl