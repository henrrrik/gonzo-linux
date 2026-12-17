#include "spellchecker.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QStringDecoder>
#include <QStringEncoder>
#include <hunspell/hunspell.hxx>

namespace {

constexpr int kMaxSpellCacheEntries = 8192;

inline bool isWordUnit(ushort c, const QChar *data, int i, int len, bool &isDigit, int &step) {
    step = 1;
    if (c < 128) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            isDigit = false;
            return true;
        }
        if (c >= '0' && c <= '9') {
            isDigit = true;
            return true;
        }
        return false;
    }
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < len) {
        const ushort low = data[i + 1].unicode();
        if (low >= 0xDC00 && low <= 0xDFFF) {
            const uint ucs4 = QChar::surrogateToUcs4(c, low);
            if (QChar::isLetterOrNumber(ucs4)) {
                isDigit = QChar::isNumber(ucs4);
                step = 2;
                return true;
            }
            return false;
        }
    }
    const QChar ch(c);
    if (ch.isLetterOrNumber()) {
        isDigit = ch.isNumber();
        return true;
    }
    return false;
}

bool rangeIntersectsAny(const TextRange &candidate, const QList<TextRange> &exclusions) {
    for (const TextRange &ex : exclusions) {
        if (candidate.start < ex.end() && ex.start < candidate.end())
            return true;
    }
    return false;
}

QStringList candidateDictionaryNames(const QString &languageCode) {
    QStringList names;
    auto add = [&names](const QString &code) {
        if (code.isEmpty())
            return;
        QString normalized = code;
        normalized.replace(QLatin1Char('-'), QLatin1Char('_'));
        if (!names.contains(normalized))
            names.append(normalized);
    };

    if (!languageCode.isEmpty()) {
        add(languageCode);
        const QLocale loc(languageCode);
        add(loc.name());
        add(languageCode.section(QLatin1Char('-'), 0, 0));
    }
    add(QLocale::system().name());
    add(QStringLiteral("en_US"));
    add(QStringLiteral("en_GB"));
    add(QStringLiteral("en"));
    return names;
}

} // namespace

SpellChecker::SpellChecker(const QString &languageCode, const QStringList &searchDirs)
    : m_searchDirs(searchDirs.isEmpty() ? defaultSearchDirs() : searchDirs) {
    loadDictionary(languageCode);
}

SpellChecker::~SpellChecker() = default;

QStringList SpellChecker::defaultSearchDirs() {
    return {
        QDir::homePath() + QStringLiteral("/.local/share/hunspell"),
        QStringLiteral("/usr/share/hunspell"),
        QStringLiteral("/usr/share/myspell/dicts"),
        QStringLiteral("/usr/share/myspell")
    };
}

void SpellChecker::setLanguage(const QString &languageCode) {
    loadDictionary(languageCode);
}

void SpellChecker::loadDictionary(const QString &languageCode) {
    QString resolvedAff;
    QString resolvedDic;
    QString resolvedName;

    const QStringList candidates = candidateDictionaryNames(languageCode);
    for (const QString &name : candidates) {
        for (const QString &dirPath : m_searchDirs) {
            const QString aff = dirPath + QLatin1Char('/') + name + QStringLiteral(".aff");
            const QString dic = dirPath + QLatin1Char('/') + name + QStringLiteral(".dic");
            if (QFileInfo::exists(aff) && QFileInfo::exists(dic)) {
                resolvedAff = aff;
                resolvedDic = dic;
                resolvedName = name;
                break;
            }
        }
        if (!resolvedAff.isEmpty())
            break;
    }

    // Fallback: pick any installed dictionary if none matched the requested locale.
    if (resolvedAff.isEmpty()) {
        for (const QString &dirPath : m_searchDirs) {
            const QDir dir(dirPath);
            if (!dir.exists())
                continue;
            const QStringList affs = dir.entryList({QStringLiteral("*.aff")}, QDir::Files, QDir::Name);
            for (const QString &affFile : affs) {
                const QString base = affFile.left(affFile.size() - 4);
                const QString aff = dir.filePath(affFile);
                const QString dic = dir.filePath(base + QStringLiteral(".dic"));
                if (QFileInfo::exists(dic)) {
                    resolvedAff = aff;
                    resolvedDic = dic;
                    resolvedName = base;
                    break;
                }
            }
            if (!resolvedAff.isEmpty())
                break;
        }
    }

    // Avoid reloading an identical dictionary (e.g. startup or no-op language event).
    if (m_hunspell && !resolvedAff.isEmpty()
        && m_loadedAffPath == resolvedAff && m_loadedDicPath == resolvedDic) {
        return;
    }

    m_hunspell.reset();
    m_dictionaryName.clear();
    m_loadedAffPath.clear();
    m_loadedDicPath.clear();
    m_dictEncoding = "UTF-8";
    m_isUtf8 = true;
    m_spellCache.clear();

    if (resolvedAff.isEmpty())
        return;

    m_hunspell = std::make_unique<Hunspell>(
        QFile::encodeName(resolvedAff).constData(),
        QFile::encodeName(resolvedDic).constData());
    m_dictionaryName = resolvedName;
    m_loadedAffPath = resolvedAff;
    m_loadedDicPath = resolvedDic;
    const std::string enc = m_hunspell->get_dict_encoding();
    m_dictEncoding = !enc.empty() ? QByteArray(enc.data(), static_cast<qsizetype>(enc.size())) : QByteArray("UTF-8");
    m_isUtf8 = (m_dictEncoding.compare("UTF-8", Qt::CaseInsensitive) == 0);
    for (const QString &ignored : std::as_const(m_ignored))
        m_hunspell->add(encodeWord(ignored));
}

std::string SpellChecker::encodeWord(const QString &word) const {
    if (m_isUtf8)
        return word.toStdString();
    QStringEncoder encoder(m_dictEncoding.constData());
    if (!encoder.isValid())
        return word.toStdString();
    const QByteArray bytes = encoder.encode(word);
    return std::string(bytes.constData(), static_cast<size_t>(bytes.size()));
}

QString SpellChecker::decodeWord(const std::string &bytes) const {
    if (m_isUtf8)
        return QString::fromUtf8(bytes.c_str(), static_cast<qsizetype>(bytes.size()));
    QStringDecoder decoder(m_dictEncoding.constData());
    if (!decoder.isValid())
        return QString::fromUtf8(bytes.c_str(), static_cast<qsizetype>(bytes.size()));
    return decoder.decode(QByteArrayView(bytes.data(), static_cast<qsizetype>(bytes.size())));
}

bool SpellChecker::checkWordCached(const QString &word) const {
    if (const auto it = m_spellCache.constFind(word); it != m_spellCache.constEnd())
        return it.value();
    const bool misspelled = !m_hunspell->spell(encodeWord(word));
    if (m_spellCache.size() >= kMaxSpellCacheEntries)
        m_spellCache.clear();
    m_spellCache.insert(word, misspelled);
    return misspelled;
}

bool SpellChecker::isMisspelled(const QString &word) const {
    if (!m_hunspell || word.size() < 2 || m_ignored.contains(word))
        return false;
    // Skip purely numeric or mixed-digit tokens like "2026" or "16MB".
    for (const QChar ch : word) {
        if (ch.isDigit())
            return false;
    }
    return checkWordCached(word);
}

QStringList SpellChecker::suggestions(const QString &word, int maxSuggestions) const {
    if (!m_hunspell || word.isEmpty())
        return {};
    const std::vector<std::string> raw = m_hunspell->suggest(encodeWord(word));
    QStringList out;
    out.reserve(std::min<int>(static_cast<int>(raw.size()), maxSuggestions));
    for (const std::string &s : raw) {
        out.append(decodeWord(s));
        if (out.size() >= maxSuggestions)
            break;
    }
    return out;
}

void SpellChecker::ignoreWord(const QString &word) {
    if (word.isEmpty())
        return;
    m_ignored.insert(word);
    m_spellCache.insert(word, false);
    if (m_hunspell)
        m_hunspell->add(encodeWord(word));
}

QList<TextRange> SpellChecker::misspelledRanges(const QString &paragraph) const {
    if (!m_hunspell || paragraph.isEmpty() || paragraph.size() > Markdown::kMaxParagraphLength)
        return {};
    return misspelledRanges(paragraph, Markdown::paragraphSpellingExclusions(paragraph));
}

QList<TextRange> SpellChecker::misspelledRanges(const QString &paragraph,
                                                const QList<TextRange> &exclusions) const {
    QList<TextRange> results;
    if (!m_hunspell || paragraph.isEmpty() || paragraph.size() > Markdown::kMaxParagraphLength)
        return results;

    const QChar *data = paragraph.constData();
    const int len = static_cast<int>(paragraph.size());
    int i = 0;

    while (i < len) {
        bool isDigit = false;
        int step = 1;
        if (!isWordUnit(data[i].unicode(), data, i, len, isDigit, step)) {
            ++i;
            continue;
        }

        const int wordStart = i;
        bool hasDigit = isDigit;
        i += step;

        while (i < len) {
            const ushort c = data[i].unicode();
            if (isWordUnit(c, data, i, len, isDigit, step)) {
                hasDigit = hasDigit || isDigit;
                i += step;
                continue;
            }
            if ((c == '\'' || c == 0x2019) && i + 1 < len) {
                bool nextDigit = false;
                int nextStep = 1;
                if (isWordUnit(data[i + 1].unicode(), data, i + 1, len, nextDigit, nextStep)) {
                    hasDigit = hasDigit || nextDigit;
                    i += 1 + nextStep;
                    continue;
                }
            }
            break;
        }

        const int wordLen = i - wordStart;
        if (hasDigit || wordLen < 2)
            continue;

        const TextRange range{wordStart, wordLen};
        if (!exclusions.isEmpty() && rangeIntersectsAny(range, exclusions))
            continue;

        const QString word = paragraph.mid(wordStart, wordLen);
        if (!m_ignored.contains(word) && checkWordCached(word))
            results.append(range);
    }
    return results;
}
