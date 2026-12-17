#include "markdown.h"

#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <limits>

namespace {

struct LinkPart {
    TextRange whole;
    TextRange label;
    TextRange destination;
};

// Visit each UTF-16 code unit at most once so incomplete or deeply nested
// brackets/backslashes can never trigger regex backtracking.
QList<LinkPart> linkParts(const QString &text) {
    QList<LinkPart> result;
    const int length = text.size();
    std::optional<int> opening;
    int index = 0;

    while (index < length) {
        const ushort ch = text.at(index).unicode();
        if (ch == '\\') {
            index += std::min(2, length - index);
            continue;
        }
        if (ch == '[')
            opening = index;
        if (ch == ']' && opening.has_value()) {
            const int start = *opening;
            opening.reset();
            if (index > start + 1 && index + 1 < length && text.at(index + 1).unicode() == '(') {
                const int labelEnd = index;
                index += 2;
                const int destinationStart = index;
                while (index < length && text.at(index).unicode() != ')') {
                    index += text.at(index).unicode() == '\\' ? std::min(2, length - index) : 1;
                }
                if (index < length && index > destinationStart) {
                    result.append(LinkPart{
                        TextRange{start, index - start + 1},
                        TextRange{start + 1, labelEnd - start - 1},
                        TextRange{destinationStart, index - destinationStart}
                    });
                }
            }
        }
        ++index;
    }
    return result;
}

template <typename Fn>
void forEachParagraph(const QString &source, Fn &&body) {
    // Bound every regex invocation, even for a file with a single huge line.
    const int length = source.size();
    int start = 0;
    for (int end = 0; end <= length; ++end) {
        const bool atEnd = end == length;
        const bool atBreak = !atEnd && Paragraphs::isBreak(source.at(end));
        if (atEnd || atBreak) {
            if (end > start && end - start <= Markdown::kMaxParagraphLength)
                body(source.mid(start, end - start), start);
            start = end + 1;
        }
    }
}

struct ParagraphFlags {
    ushort firstNonSpace = 0;
    bool startsWithHash = false;
    bool hasStar = false;
    bool hasDoubleStar = false;
    bool hasUnderscore = false;
    bool hasDoubleUnderscore = false;
    bool hasBacktick = false;
    bool hasBracketPair = false;
};

// Single O(n) pre-scan so plain prose paragraphs skip all regex engines.
ParagraphFlags scanParagraphFlags(const QString &paragraph) {
    ParagraphFlags f;
    const QChar *data = paragraph.constData();
    const int len = static_cast<int>(paragraph.size());
    if (len == 0)
        return f;

    f.startsWithHash = (data[0].unicode() == '#');
    bool seenOpenBracket = false;
    ushort prev = 0;
    for (int i = 0; i < len; ++i) {
        const ushort c = data[i].unicode();
        if (f.firstNonSpace == 0 && !data[i].isSpace())
            f.firstNonSpace = c;
        if (c == '*') {
            f.hasStar = true;
            if (prev == '*')
                f.hasDoubleStar = true;
        } else if (c == '_') {
            f.hasUnderscore = true;
            if (prev == '_')
                f.hasDoubleUnderscore = true;
        } else if (c == '`') {
            f.hasBacktick = true;
        } else if (c == '[') {
            seenOpenBracket = true;
        } else if (c == ']' && seenOpenBracket) {
            f.hasBracketPair = true;
        }
        prev = c;
    }
    return f;
}

// Linear-time replacement for `([^`]+)` avoiding PCRE2 invocation overhead.
QList<TextRange> codeSpans(const QString &paragraph) {
    QList<TextRange> out;
    const QChar *data = paragraph.constData();
    const int len = static_cast<int>(paragraph.size());
    int i = 0;
    while (i < len) {
        if (data[i].unicode() != '`') {
            ++i;
            continue;
        }
        const int open = i;
        int j = i + 1;
        while (j < len && data[j].unicode() != '`')
            ++j;
        if (j == i + 1) {
            // Back-to-back ``: let the second backtick try opening a span.
            i = j;
            continue;
        }
        if (j < len) {
            out.append(TextRange{open, j - open + 1});
            i = j + 1;
        } else {
            break;
        }
    }
    return out;
}

QRegularExpression compileParagraphRegex(const QString &pattern) {
    // Paragraphs are split before matching, so anchors bind strictly to the
    // paragraph start/end (never after U+000B, U+000C, or U+0085).
    return QRegularExpression(pattern);
}

const QRegularExpression &headingRegex() {
    static const QRegularExpression re = compileParagraphRegex(QStringLiteral("^(#{1,6}[\\t ]+)(.*)$"));
    return re;
}

const QRegularExpression &quoteRegex() {
    static const QRegularExpression re = compileParagraphRegex(QStringLiteral("^(\\s*>+\\s?)(.*)$"));
    return re;
}

const QRegularExpression &listRegex() {
    static const QRegularExpression re = compileParagraphRegex(QStringLiteral("^(\\s*(?:[-+*]|\\d+[.)])\\s+)"));
    return re;
}

const QRegularExpression &hrRegex() {
    static const QRegularExpression re = compileParagraphRegex(QStringLiteral("^\\s{0,3}([-*_])(?:\\s*\\1){2,}\\s*$"));
    return re;
}

const QRegularExpression &boldRegex() {
    static const QRegularExpression re = compileParagraphRegex(QStringLiteral("(\\*\\*|__)(.+?)(\\1)"));
    return re;
}

const QRegularExpression &italicRegex() {
    static const QRegularExpression re = compileParagraphRegex(
        QStringLiteral("(?<!\\*)\\*([^*\n]+)\\*(?!\\*)|(?<![\\p{L}\\p{N}_])_([^_\n]+)_(?![\\p{L}\\p{N}_])"));
    return re;
}

} // namespace

namespace Paragraphs {

bool isBreak(QChar ch) {
    const ushort u = ch.unicode();
    return u == 10 || u == 13 || u == 0x2028 || u == 0x2029;
}

TextRange range(const QString &text, TextRange covering) {
    const int length = text.size();
    int start = std::clamp(covering.start, 0, length);
    int end = std::clamp(covering.end(), start, length);

    // Treat CRLF as a single boundary even when the caret sits between CR and LF.
    if (start > 0 && start < length && text.at(start).unicode() == 10 && text.at(start - 1).unicode() == 13)
        --start;
    while (start > 0 && !isBreak(text.at(start - 1)))
        --start;

    if (end > 0 && covering.length > 0 && isBreak(text.at(end - 1))) {
        if (end < length && text.at(end - 1).unicode() == 13 && text.at(end).unicode() == 10)
            ++end;
    } else {
        while (end < length && !isBreak(text.at(end)))
            ++end;
        if (end < length) {
            const ushort delim = text.at(end).unicode();
            ++end;
            if (delim == 13 && end < length && text.at(end).unicode() == 10)
                ++end;
        }
    }
    return TextRange{start, end - start};
}

} // namespace Paragraphs

namespace Markdown {

ParagraphAnalysis analyzeParagraph(const QString &paragraph) {
    ParagraphAnalysis out;
    if (paragraph.isEmpty() || paragraph.size() > kMaxParagraphLength)
        return out;

    const ParagraphFlags flags = scanParagraphFlags(paragraph);
    const QList<LinkPart> links = flags.hasBracketPair ? linkParts(paragraph) : QList<LinkPart>{};

    auto insideLinkDestination = [&links](int pos) {
        for (const LinkPart &link : links) {
            if (pos >= link.destination.start && pos < link.destination.end())
                return true;
        }
        return false;
    };

    // 1. Block-level rules (each guarded by first-character check).
    if (flags.startsWithHash) {
        const QRegularExpressionMatch m = headingRegex().match(paragraph);
        if (m.hasMatch()) {
            const int mStart = static_cast<int>(m.capturedStart(1));
            const int mLen = static_cast<int>(m.capturedLength(1));
            if (mStart >= 0 && mLen > 0)
                out.spans.append(MarkdownSpan{mStart, mLen, MarkdownStyle::Marker, 0});
            const int hStart = static_cast<int>(m.capturedStart(2));
            const int hLen = static_cast<int>(m.capturedLength(2));
            if (hStart >= 0 && hLen > 0) {
                int level = 0;
                while (level < mLen && paragraph.at(mStart + level) == QLatin1Char('#'))
                    ++level;
                out.spans.append(MarkdownSpan{hStart, hLen, MarkdownStyle::Heading, std::clamp(level, 1, 6)});
            }
        }
    }

    if (flags.firstNonSpace == '>') {
        const QRegularExpressionMatch m = quoteRegex().match(paragraph);
        if (m.hasMatch()) {
            const int mStart = static_cast<int>(m.capturedStart(1));
            const int mLen = static_cast<int>(m.capturedLength(1));
            if (mStart >= 0 && mLen > 0)
                out.spans.append(MarkdownSpan{mStart, mLen, MarkdownStyle::Marker, 0});
            const int qStart = static_cast<int>(m.capturedStart(2));
            const int qLen = static_cast<int>(m.capturedLength(2));
            if (qStart >= 0 && qLen > 0)
                out.spans.append(MarkdownSpan{qStart, qLen, MarkdownStyle::Quote, 0});
        }
    }

    if (flags.firstNonSpace == '-' || flags.firstNonSpace == '+' || flags.firstNonSpace == '*'
        || (flags.firstNonSpace >= '0' && flags.firstNonSpace <= '9')) {
        const QRegularExpressionMatch m = listRegex().match(paragraph);
        if (m.hasMatch()) {
            const int start = static_cast<int>(m.capturedStart(1));
            const int len = static_cast<int>(m.capturedLength(1));
            if (start >= 0 && len > 0)
                out.spans.append(MarkdownSpan{start, len, MarkdownStyle::Marker, 0});
        }
    }

    if (flags.firstNonSpace == '-' || flags.firstNonSpace == '*' || flags.firstNonSpace == '_') {
        const QRegularExpressionMatch m = hrRegex().match(paragraph);
        if (m.hasMatch()) {
            const int start = static_cast<int>(m.capturedStart(0));
            const int len = static_cast<int>(m.capturedLength(0));
            if (start >= 0 && len > 0)
                out.spans.append(MarkdownSpan{start, len, MarkdownStyle::Marker, 0});
        }
    }

    // 2. Inline emphasis (skipped when syntax chars are absent).
    if (flags.hasDoubleStar || flags.hasDoubleUnderscore) {
        QRegularExpressionMatchIterator it = boldRegex().globalMatch(paragraph);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const int mStart = static_cast<int>(m.capturedStart(0));
            const int mEnd = static_cast<int>(m.capturedEnd(0));
            if (mEnd > mStart && !links.isEmpty()
                && (insideLinkDestination(mStart) || insideLinkDestination(mEnd - 1))) {
                continue;
            }
            for (const auto &[group, style] : std::initializer_list<std::pair<int, MarkdownStyle>>{
                     {1, MarkdownStyle::Marker}, {2, MarkdownStyle::Bold}, {3, MarkdownStyle::Marker}}) {
                const int s = static_cast<int>(m.capturedStart(group));
                const int l = static_cast<int>(m.capturedLength(group));
                if (s >= 0 && l > 0)
                    out.spans.append(MarkdownSpan{s, l, style, 0});
            }
        }
    }

    if (flags.hasStar || flags.hasUnderscore) {
        QRegularExpressionMatchIterator it = italicRegex().globalMatch(paragraph);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const int mStart = static_cast<int>(m.capturedStart(0));
            const int mEnd = static_cast<int>(m.capturedEnd(0));
            if (mEnd > mStart && !links.isEmpty()
                && (insideLinkDestination(mStart) || insideLinkDestination(mEnd - 1))) {
                continue;
            }
            for (const auto &[group, style] : std::initializer_list<std::pair<int, MarkdownStyle>>{
                     {0, MarkdownStyle::Marker}, {1, MarkdownStyle::Italic}, {2, MarkdownStyle::Italic}}) {
                const int s = static_cast<int>(m.capturedStart(group));
                const int l = static_cast<int>(m.capturedLength(group));
                if (s >= 0 && l > 0)
                    out.spans.append(MarkdownSpan{s, l, style, 0});
            }
        }
    }

    // 3. Links and inline code (code runs last so emphasis inside backticks renders as code).
    for (const LinkPart &link : links) {
        out.spans.append(MarkdownSpan{link.whole.start, link.whole.length, MarkdownStyle::Marker, 0});
        out.spans.append(MarkdownSpan{link.label.start, link.label.length, MarkdownStyle::Link, 0});
    }

    if (flags.hasBacktick) {
        const QList<TextRange> codes = codeSpans(paragraph);
        out.spellingExclusions.reserve(codes.size() + links.size());
        for (const TextRange &code : codes) {
            out.spans.append(MarkdownSpan{code.start, code.length, MarkdownStyle::Code, 0});
            out.spellingExclusions.append(code);
        }
    }
    for (const LinkPart &link : links)
        out.spellingExclusions.append(link.destination);

    return out;
}

QList<MarkdownSpan> paragraphSpans(const QString &paragraph) {
    return analyzeParagraph(paragraph).spans;
}

QList<MarkdownSpan> spans(const QString &text) {
    QList<MarkdownSpan> result;
    forEachParagraph(text, [&result](const QString &paragraph, int start) {
        for (MarkdownSpan span : paragraphSpans(paragraph)) {
            span.start += start;
            result.append(span);
        }
    });
    return result;
}

QList<TextRange> paragraphSpellingExclusions(const QString &paragraph) {
    QList<TextRange> ranges;
    if (paragraph.isEmpty() || paragraph.size() > kMaxParagraphLength)
        return ranges;

    const ParagraphFlags flags = scanParagraphFlags(paragraph);
    if (flags.hasBacktick)
        ranges = codeSpans(paragraph);
    if (flags.hasBracketPair) {
        for (const LinkPart &link : linkParts(paragraph))
            ranges.append(link.destination);
    }
    return ranges;
}

QList<TextRange> spellingExclusions(const QString &text) {
    QList<TextRange> ranges;
    forEachParagraph(text, [&ranges](const QString &paragraph, int start) {
        for (TextRange r : paragraphSpellingExclusions(paragraph)) {
            r.start += start;
            ranges.append(r);
        }
    });
    return ranges;
}

} // namespace Markdown

namespace EditorCommands {

TextMutation wrap(const QString &text, TextRange selection, const QString &marker) {
    const QString selected = text.mid(selection.start, selection.length);
    return TextMutation{
        selection,
        marker + selected + marker,
        TextRange{selection.start + static_cast<int>(marker.size()), selection.length}
    };
}

TextMutation link(const QString &text, TextRange selection, const std::optional<QString> &destination) {
    const QString label = selection.length == 0
        ? QStringLiteral("link text")
        : text.mid(selection.start, selection.length);
    QString escapedLabel = label;
    escapedLabel.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escapedLabel.replace(QLatin1Char('['), QStringLiteral("\\["));
    escapedLabel.replace(QLatin1Char(']'), QStringLiteral("\\]"));

    QString url = destination.value_or(QStringLiteral("https://"));
    url.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    url.replace(QLatin1Char('('), QStringLiteral("\\("));
    url.replace(QLatin1Char(')'), QStringLiteral("\\)"));

    const QString replacement = QLatin1Char('[') + escapedLabel + QStringLiteral("](") + url + QLatin1Char(')');
    const int labelLength = static_cast<int>(escapedLabel.size());

    TextRange newSelection;
    if (selection.length == 0) {
        newSelection = TextRange{selection.start + 1, labelLength};
    } else if (!destination.has_value()) {
        newSelection = TextRange{selection.start + labelLength + 3, static_cast<int>(url.size())};
    } else {
        newSelection = TextRange{selection.start + static_cast<int>(replacement.size()), 0};
    }
    return TextMutation{selection, replacement, newSelection};
}

std::optional<QString> linkDestination(const QString &text) {
    if (text.size() > 2048)
        return std::nullopt;
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;
    const QUrl url(trimmed, QUrl::StrictMode);
    if (!url.isValid())
        return std::nullopt;
    const QString scheme = url.scheme().toLower();
    if (scheme != QStringLiteral("https") && scheme != QStringLiteral("http")
        && scheme != QStringLiteral("mailto"))
        return std::nullopt;
    return trimmed;
}

TextMutation newline(const QString &text, TextRange selection, bool soft,
                     std::optional<TextRange> paragraphRange) {
    static const QRegularExpression listRegex(
        QStringLiteral("^(\\s*)([-+*]|\\d+[.)]|>+)\\s+(.*)$"));

    TextRange range = selection;
    QString insertion = soft ? QStringLiteral("\n") : QStringLiteral("\n\n");

    if (!soft) {
        const TextRange paragraph = paragraphRange.value_or(
            Paragraphs::range(text, TextRange{selection.start, 0}));
        const int prefixLen = std::min(Markdown::kMaxParagraphLength,
                                       std::max(0, selection.start - paragraph.start));
        const QString line = text.mid(paragraph.start, prefixLen);
        const QRegularExpressionMatch match = listRegex.match(line);
        if (match.hasMatch()) {
            // An item is empty only when nothing but whitespace follows the
            // caret too; Return right after a marker must keep the item text.
            const int restStart = selection.end();
            const int restLen = std::min(Markdown::kMaxParagraphLength,
                                         std::max(0, paragraph.end() - restStart));
            const QString rest = text.mid(restStart, restLen);
            const bool emptyAfter = rest.trimmed().isEmpty();

            if (match.capturedLength(3) == 0 && emptyAfter
                && selection.start - paragraph.start <= Markdown::kMaxParagraphLength) {
                range = TextRange{paragraph.start, selection.end() - paragraph.start};
                insertion = QStringLiteral("\n");
            } else {
                QString marker = match.captured(2);
                if (marker.size() >= 2 && (marker.endsWith(QLatin1Char('.')) || marker.endsWith(QLatin1Char(')')))) {
                    bool ok = false;
                    const qulonglong number = marker.left(marker.size() - 1).toULongLong(&ok);
                    if (ok && number < static_cast<qulonglong>(std::numeric_limits<int>::max())) {
                        marker = QString::number(number + 1) + marker.right(1);
                    }
                }
                insertion = QLatin1Char('\n') + match.captured(1) + marker + QLatin1Char(' ');
            }
        }
    }

    return TextMutation{
        range,
        insertion,
        TextRange{range.start + static_cast<int>(insertion.size()), 0}
    };
}

std::optional<TextMutation> deleteBackward(const QString &text, TextRange selection) {
    if (selection.length == 0 && selection.start >= 2
        && text.at(selection.start - 2) == QLatin1Char('\n')
        && text.at(selection.start - 1) == QLatin1Char('\n')) {
        const TextRange range{selection.start - 2, 2};
        return TextMutation{range, QString(), TextRange{range.start, 0}};
    }
    return std::nullopt;
}

QString normalize(const QString &text) {
    if (!text.contains(QLatin1Char('\r')))
        return text;
    QString out = text;
    out.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    out.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return out;
}

} // namespace EditorCommands
