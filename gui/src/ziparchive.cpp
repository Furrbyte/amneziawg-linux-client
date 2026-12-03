// SPDX-License-Identifier: MIT OR Apache-2.0
#include "ziparchive.h"

#include <QDateTime>

#include <zlib.h>

namespace ZipArchive {

namespace {

quint16 u16(const QByteArray &b, qsizetype o)
{
    return quint16(quint8(b[o])) | quint16(quint8(b[o + 1])) << 8;
}

quint32 u32(const QByteArray &b, qsizetype o)
{
    return quint32(u16(b, o)) | quint32(u16(b, o + 2)) << 16;
}

void put16(QByteArray &b, quint16 v)
{
    b.append(char(v & 0xff));
    b.append(char(v >> 8));
}

void put32(QByteArray &b, quint32 v)
{
    put16(b, quint16(v & 0xffff));
    put16(b, quint16(v >> 16));
}

bool inflateRaw(const QByteArray &in, qint64 expected, QByteArray *out)
{
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
        return false;
    out->resize(expected);
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.constData()));
    zs.avail_in = uInt(in.size());
    zs.next_out = reinterpret_cast<Bytef *>(out->data());
    zs.avail_out = uInt(expected);
    const int rc = inflate(&zs, Z_FINISH);
    const bool ok = rc == Z_STREAM_END && qint64(zs.total_out) == expected;
    inflateEnd(&zs);
    return ok;
}

QByteArray deflateRaw(const QByteArray &in)
{
    z_stream zs{};
    if (deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return {};
    QByteArray out;
    out.resize(qsizetype(deflateBound(&zs, uLong(in.size()))));
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.constData()));
    zs.avail_in = uInt(in.size());
    zs.next_out = reinterpret_cast<Bytef *>(out.data());
    zs.avail_out = uInt(out.size());
    const int rc = deflate(&zs, Z_FINISH);
    out.resize(qsizetype(zs.total_out));
    deflateEnd(&zs);
    return rc == Z_STREAM_END ? out : QByteArray();
}

} // namespace

bool read(const QByteArray &zip, QList<Entry> *entries, QString *error, qint64 maxEntrySize)
{
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return false;
    };
    // End of central directory: last 22..(22+65535) bytes.
    qsizetype eocd = -1;
    for (qsizetype i = zip.size() - 22; i >= 0 && i >= zip.size() - 22 - 65535; --i) {
        if (u32(zip, i) == 0x06054b50) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0)
        return fail(QStringLiteral("not a ZIP archive"));
    const quint16 count = u16(zip, eocd + 10);
    const quint32 cdSize = u32(zip, eocd + 12);
    const quint32 cdOffset = u32(zip, eocd + 16);
    if (count > 1000 || qint64(cdOffset) + cdSize > eocd)
        return fail(QStringLiteral("unsupported or damaged ZIP archive"));

    qsizetype p = cdOffset;
    for (int i = 0; i < count; ++i) {
        if (p + 46 > zip.size() || u32(zip, p) != 0x02014b50)
            return fail(QStringLiteral("damaged ZIP central directory"));
        const quint16 flags = u16(zip, p + 8);
        const quint16 method = u16(zip, p + 10);
        const quint32 crc = u32(zip, p + 16);
        const quint32 csize = u32(zip, p + 20);
        const quint32 usize = u32(zip, p + 24);
        const quint16 nameLen = u16(zip, p + 28);
        const quint16 extraLen = u16(zip, p + 30);
        const quint16 commentLen = u16(zip, p + 32);
        const quint32 localOffset = u32(zip, p + 42);
        if (p + 46 + nameLen > zip.size())
            return fail(QStringLiteral("damaged ZIP central directory"));
        const QString name = QString::fromUtf8(zip.mid(p + 46, nameLen));
        p += 46 + nameLen + extraLen + commentLen;

        if (name.endsWith(QLatin1Char('/')))
            continue; // directory
        if (flags & 0x1)
            return fail(QStringLiteral("encrypted ZIP archives are not supported"));
        if (csize == 0xffffffffu || usize == 0xffffffffu || qint64(usize) > maxEntrySize)
            return fail(QStringLiteral("\"%1\" is too large").arg(name));
        if (qint64(localOffset) + 30 > zip.size() || u32(zip, localOffset) != 0x04034b50)
            return fail(QStringLiteral("damaged ZIP entry \"%1\"").arg(name));
        const qsizetype dataStart = localOffset + 30 + u16(zip, localOffset + 26) + u16(zip, localOffset + 28);
        if (dataStart + qint64(csize) > zip.size())
            return fail(QStringLiteral("truncated ZIP entry \"%1\"").arg(name));
        const QByteArray raw = zip.mid(dataStart, csize);
        QByteArray data;
        if (method == 0) {
            data = raw;
        } else if (method == 8) {
            if (!inflateRaw(raw, usize, &data))
                return fail(QStringLiteral("could not decompress \"%1\"").arg(name));
        } else {
            return fail(QStringLiteral("\"%1\" uses an unsupported compression method").arg(name));
        }
        if (quint32(crc32(0, reinterpret_cast<const Bytef *>(data.constData()), uInt(data.size()))) != crc)
            return fail(QStringLiteral("checksum mismatch in \"%1\"").arg(name));
        entries->append({name, data});
    }
    return true;
}

QByteArray write(const QList<Entry> &entries)
{
    QByteArray out;
    QByteArray central;
    const QDateTime now = QDateTime::currentDateTime();
    const quint16 dosTime = quint16((now.time().hour() << 11) | (now.time().minute() << 5) | (now.time().second() / 2));
    const quint16 dosDate = quint16(((now.date().year() - 1980) << 9) | (now.date().month() << 5) | now.date().day());

    for (const Entry &e : entries) {
        const QByteArray name = e.first.toUtf8();
        const quint32 crc = quint32(crc32(0, reinterpret_cast<const Bytef *>(e.second.constData()), uInt(e.second.size())));
        QByteArray body = deflateRaw(e.second);
        quint16 method = 8;
        if (body.isEmpty() || body.size() >= e.second.size()) {
            body = e.second;
            method = 0;
        }
        const quint32 offset = quint32(out.size());

        put32(out, 0x04034b50);
        put16(out, 20);
        put16(out, 0x0800); // UTF-8 names
        put16(out, method);
        put16(out, dosTime);
        put16(out, dosDate);
        put32(out, crc);
        put32(out, quint32(body.size()));
        put32(out, quint32(e.second.size()));
        put16(out, quint16(name.size()));
        put16(out, 0);
        out.append(name);
        out.append(body);

        put32(central, 0x02014b50);
        put16(central, 0x031e); // made by: Unix, 3.0
        put16(central, 20);
        put16(central, 0x0800);
        put16(central, method);
        put16(central, dosTime);
        put16(central, dosDate);
        put32(central, crc);
        put32(central, quint32(body.size()));
        put32(central, quint32(e.second.size()));
        put16(central, quint16(name.size()));
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, quint32(0100600) << 16); // -rw-------
        put32(central, offset);
        central.append(name);
    }
    const quint32 cdOffset = quint32(out.size());
    out.append(central);
    put32(out, 0x06054b50);
    put16(out, 0);
    put16(out, 0);
    put16(out, quint16(entries.size()));
    put16(out, quint16(entries.size()));
    put32(out, quint32(central.size()));
    put32(out, cdOffset);
    put16(out, 0);
    return out;
}

} // namespace ZipArchive
