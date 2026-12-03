// SPDX-License-Identifier: MIT OR Apache-2.0
// Tiny ZIP reader/writer (stored + deflate) for importing/exporting tunnel bundles.
#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>

namespace ZipArchive {

using Entry = QPair<QString, QByteArray>; // file name, contents

// Reads every regular file of a ZIP archive. Fails closed on anything unusual
// (encryption, zip64, unsupported compression, oversized entries).
bool read(const QByteArray &zip, QList<Entry> *entries, QString *error, qint64 maxEntrySize = 1024 * 1024);

QByteArray write(const QList<Entry> &entries);

} // namespace ZipArchive
