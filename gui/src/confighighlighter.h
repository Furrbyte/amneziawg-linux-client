// SPDX-License-Identifier: MIT OR Apache-2.0
// Syntax highlighting for the tunnel editor (like the Windows client's editor).
#pragma once

#include <QColor>
#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QSyntaxHighlighter>
#include <qqmlregistration.h>

class ConfigHighlighterImpl;

class ConfigHighlighter : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickTextDocument *document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)

public:
    explicit ConfigHighlighter(QObject *parent = nullptr);

    QQuickTextDocument *document() const { return m_document; }
    void setDocument(QQuickTextDocument *doc);
    bool dark() const { return m_dark; }
    void setDark(bool dark);

Q_SIGNALS:
    void documentChanged();
    void darkChanged();

private:
    QPointer<QQuickTextDocument> m_document;
    QPointer<ConfigHighlighterImpl> m_impl; // owned by the QTextDocument
    bool m_dark = false;
};
