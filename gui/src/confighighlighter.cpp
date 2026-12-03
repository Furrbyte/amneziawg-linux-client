// SPDX-License-Identifier: MIT OR Apache-2.0
#include "confighighlighter.h"

#include "awgkeys.h"

#include <QRegularExpression>
#include <QTextDocument>

class ConfigHighlighterImpl : public QSyntaxHighlighter
{
public:
    explicit ConfigHighlighterImpl(QTextDocument *doc)
        : QSyntaxHighlighter(doc)
    {
    }

    void setDark(bool dark)
    {
        m_dark = dark;
        rehighlight();
    }

protected:
    void highlightBlock(const QString &text) override
    {
        // Block state: 0 = before any section, 1 = [Interface], 2 = [Peer].
        int section = previousBlockState() < 0 ? 0 : previousBlockState();

        QTextCharFormat comment;
        comment.setForeground(m_dark ? QColor(0x8a, 0x93, 0x9e) : QColor(0x6a, 0x73, 0x7d));
        comment.setFontItalic(true);
        QTextCharFormat header;
        header.setForeground(m_dark ? QColor(0xc6, 0x9e, 0xff) : QColor(0x6f, 0x42, 0xc1));
        header.setFontWeight(QFont::Bold);
        QTextCharFormat key;
        key.setForeground(m_dark ? QColor(0x6c, 0xb6, 0xff) : QColor(0x00, 0x5c, 0xc5));
        QTextCharFormat obfKey;
        obfKey.setForeground(m_dark ? QColor(0x56, 0xd3, 0x64) : QColor(0x1a, 0x7f, 0x37));
        obfKey.setFontWeight(QFont::DemiBold);
        QTextCharFormat secret;
        secret.setForeground(m_dark ? QColor(0xff, 0xab, 0x70) : QColor(0xb3, 0x5c, 0x00));
        QTextCharFormat value;
        value.setForeground(m_dark ? QColor(0xe6, 0xed, 0xf3) : QColor(0x24, 0x29, 0x2f));
        QTextCharFormat error;
        error.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        error.setUnderlineColor(QColor(0xd7, 0x3a, 0x49));
        error.setForeground(m_dark ? QColor(0xff, 0x7b, 0x72) : QColor(0xcf, 0x22, 0x2e));

        const int hash = text.indexOf(QLatin1Char('#'));
        const QString code = hash >= 0 ? text.left(hash) : text;
        if (hash >= 0)
            setFormat(hash, text.size() - hash, comment);

        const QString trimmed = code.trimmed();
        if (trimmed.startsWith(QLatin1Char('['))) {
            const int start = code.indexOf(QLatin1Char('['));
            const QString name = trimmed.mid(1, trimmed.size() - 2).trimmed();
            if (trimmed.endsWith(QLatin1Char(']')) && name.compare(QLatin1String("Interface"), Qt::CaseInsensitive) == 0)
                section = 1;
            else if (trimmed.endsWith(QLatin1Char(']')) && name.compare(QLatin1String("Peer"), Qt::CaseInsensitive) == 0)
                section = 2;
            else
                section = 0;
            setFormat(start, trimmed.size(), section ? header : error);
            setCurrentBlockState(section);
            return;
        }
        setCurrentBlockState(section);
        if (trimmed.isEmpty())
            return;

        const int eq = code.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            setFormat(0, code.size(), error);
            return;
        }
        const QString rawKey = code.left(eq).trimmed();
        const int keyStart = code.indexOf(rawKey);
        const QString canon = section ? AwgKeys::canonicalKey(section == 2, rawKey) : QString();
        if (canon.isEmpty())
            setFormat(keyStart, rawKey.size(), error);
        else
            setFormat(keyStart, rawKey.size(), AwgKeys::obfuscationKeys().contains(canon) ? obfKey : key);

        const QString val = code.mid(eq + 1).trimmed();
        if (val.isEmpty())
            return;
        const int valStart = code.indexOf(val, eq + 1);
        const bool isKey = canon == QLatin1String("PrivateKey") || canon == QLatin1String("PublicKey")
            || canon == QLatin1String("PresharedKey") || canon == QLatin1String("HeaderProtectionKey");
        if (isKey && !AwgKeys::isBase64Key(val))
            setFormat(valStart, val.size(), error);
        else
            setFormat(valStart, val.size(), isKey ? secret : value);
    }

private:
    bool m_dark = false;
};

ConfigHighlighter::ConfigHighlighter(QObject *parent)
    : QObject(parent)
{
}

void ConfigHighlighter::setDocument(QQuickTextDocument *doc)
{
    if (doc == m_document)
        return;
    delete m_impl.data();
    m_document = doc;
    if (doc && doc->textDocument()) {
        m_impl = new ConfigHighlighterImpl(doc->textDocument());
        m_impl->setDark(m_dark);
    }
    Q_EMIT documentChanged();
}

void ConfigHighlighter::setDark(bool dark)
{
    if (dark == m_dark)
        return;
    m_dark = dark;
    if (m_impl)
        m_impl->setDark(dark);
    Q_EMIT darkChanged();
}
