#include "searchcontroller.h"

#include <QStringView>
#include <algorithm>

int SearchController::currentMatchStart() const {
    if (m_currentIndex < 0 || m_currentIndex >= m_matches.size())
        return -1;
    return m_matches.at(m_currentIndex);
}

void SearchController::setQuery(const QString &query, const QString &text, int anchorPos) {
    m_query = query;
    refresh(text, anchorPos, false);
}

void SearchController::refresh(const QString &text, int anchorPos, bool keepIndex) {
    m_matches.clear();
    if (!m_query.isEmpty()) {
        const int qLen = static_cast<int>(m_query.size());
        qsizetype idx = 0;
        while ((idx = text.indexOf(m_query, idx, Qt::CaseInsensitive)) >= 0) {
            m_matches.append(static_cast<int>(idx));
            idx += std::max(1, qLen);
        }
    }

    if (m_matches.isEmpty()) {
        m_currentIndex = -1;
    } else if (keepIndex && m_currentIndex >= 0 && m_currentIndex < m_matches.size()) {
        // Keep current index if still valid.
    } else {
        m_currentIndex = 0;
        for (int i = 0; i < m_matches.size(); ++i) {
            if (m_matches.at(i) >= anchorPos) {
                m_currentIndex = i;
                break;
            }
        }
    }
}

void SearchController::updateForEdit(const QString &newText, int position, int charsRemoved, int charsAdded) {
    const int qLen = static_cast<int>(m_query.size());
    if (qLen <= 0)
        return;

    const int textLen = static_cast<int>(newText.size());
    const int delta = charsAdded - charsRemoved;
    const int oldEditEnd = position + charsRemoved;
    const int newEditEnd = position + charsAdded;

    QList<int> updated;
    updated.reserve(m_matches.size() + 4);

    // 1. Keep every prefix match whose entire span lies strictly before `position`.
    int idx = 0;
    while (idx < m_matches.size() && m_matches.at(idx) + qLen <= position) {
        updated.append(m_matches.at(idx));
        ++idx;
    }

    // 2. Skip old matches starting inside [position - qLen + 1, oldEditEnd),
    // tracking whether the last skipped match extended past oldEditEnd (which
    // could have suppressed an earlier match in the suffix before this edit).
    int straddlingOldEnd = oldEditEnd;
    while (idx < m_matches.size() && m_matches.at(idx) < oldEditEnd) {
        straddlingOldEnd = std::max(straddlingOldEnd, m_matches.at(idx) + qLen);
        ++idx;
    }

    // `idx` now points to the first old match with `m >= oldEditEnd`.
    const int prefixEnd = updated.isEmpty() ? 0 : (updated.back() + qLen);
    int cursor = std::max({0, prefixEnd, position - qLen + 1});

    // Scan forward in `newText` until greedy left-to-right matching is
    // guaranteed re-synchronized with the untouched suffix of `m_matches`.
    int syncLimit = std::max(newEditEnd, straddlingOldEnd + delta);
    const QStringView view(newText);

    while (cursor < textLen) {
        // Advance `idx` past any shifted suffix match that starts before `cursor`.
        while (idx < m_matches.size() && m_matches.at(idx) + delta < cursor) {
            syncLimit = std::max(syncLimit, m_matches.at(idx) + delta + qLen);
            ++idx;
        }

        // Once past the edit and past any straddling old match's span, no new
        // match can start before the next shifted suffix match; copy the rest.
        if (cursor >= syncLimit) {
            for (; idx < m_matches.size(); ++idx)
                updated.append(m_matches.at(idx) + delta);
            break;
        }

        const int searchEnd = std::min(textLen, syncLimit + qLen - 1);
        if (searchEnd - cursor < qLen) {
            cursor = syncLimit;
            continue;
        }

        const qsizetype rel = view.sliced(cursor, searchEnd - cursor).indexOf(m_query, 0, Qt::CaseInsensitive);
        if (rel < 0) {
            cursor = syncLimit;
            continue;
        }

        const int found = cursor + static_cast<int>(rel);
        // Re-advance suffix pointer up to `found`.
        while (idx < m_matches.size() && m_matches.at(idx) + delta < found) {
            syncLimit = std::max(syncLimit, m_matches.at(idx) + delta + qLen);
            ++idx;
        }

        // Exact re-sync on a shifted suffix match past the edited region.
        if (found >= newEditEnd && idx < m_matches.size() && m_matches.at(idx) + delta == found) {
            for (; idx < m_matches.size(); ++idx)
                updated.append(m_matches.at(idx) + delta);
            break;
        }

        updated.append(found);
        cursor = found + qLen;
    }

    m_matches = std::move(updated);

    if (m_matches.isEmpty()) {
        m_currentIndex = -1;
    } else if (m_currentIndex < 0 || m_currentIndex >= m_matches.size()) {
        m_currentIndex = 0;
    }
}

void SearchController::clear() {
    m_query.clear();
    m_matches.clear();
    m_currentIndex = -1;
}

void SearchController::stepNext(const QString &text, int fromPos) {
    if (m_matches.isEmpty())
        return;
    if (fromPos >= 0 && m_currentIndex < 0)
        refresh(text, fromPos, false);
    else
        m_currentIndex = (m_currentIndex + 1) % m_matches.size();
}

void SearchController::stepPrevious(const QString &text, int fromPos) {
    if (m_matches.isEmpty())
        return;
    if (fromPos >= 0 && m_currentIndex < 0)
        refresh(text, fromPos, false);
    else
        m_currentIndex = (m_currentIndex - 1 + m_matches.size()) % m_matches.size();
}

QVariantMap SearchController::currentMatchMap() const {
    if (m_currentIndex < 0 || m_currentIndex >= m_matches.size())
        return {{QStringLiteral("found"), false}};
    return {
        {QStringLiteral("found"), true},
        {QStringLiteral("start"), m_matches.at(m_currentIndex)},
        {QStringLiteral("length"), static_cast<int>(m_query.size())},
        {QStringLiteral("index"), m_currentIndex},
        {QStringLiteral("count"), static_cast<int>(m_matches.size())}
    };
}
