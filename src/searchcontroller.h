#pragma once

#include <QList>
#include <QString>
#include <QVariantMap>

// Owns case-insensitive, non-overlapping document search state with exact
// incremental match updates on edits.
class SearchController {
public:
    const QString &query() const { return m_query; }
    const QList<int> &matches() const { return m_matches; }
    int matchCount() const { return static_cast<int>(m_matches.size()); }
    int currentIndex() const { return m_currentIndex; }
    int currentMatchStart() const;
    bool isActive() const { return !m_query.isEmpty(); }

    void setQuery(const QString &query, const QString &text, int anchorPos);
    void refresh(const QString &text, int anchorPos, bool keepIndex = false);
    void updateForEdit(const QString &newText, int position, int charsRemoved, int charsAdded);
    void clear();

    void stepNext(const QString &text, int fromPos);
    void stepPrevious(const QString &text, int fromPos);
    QVariantMap currentMatchMap() const;

private:
    QString m_query;
    QList<int> m_matches;
    int m_currentIndex = -1;
};
