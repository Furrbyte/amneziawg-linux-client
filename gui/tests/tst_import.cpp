// SPDX-License-Identifier: MIT OR Apache-2.0
// Unit tests for vpn:// key decoding, tunnel name sanitizing and the ZIP codec.
#include "amneziakey.h"
#include "awgkeys.h"
#include "ziparchive.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

namespace {

const QString kPriv = QStringLiteral("yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk=");
const QString kPub = QStringLiteral("xTIBA5rboUvnH4htodjb6e697QjLERt1NAB4mZqp8Dg=");

QString makeKey(const QJsonObject &root)
{
    const QByteArray packed = qCompress(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return QStringLiteral("vpn://")
        + QString::fromLatin1(packed.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QJsonObject container(const QJsonObject &last)
{
    QJsonObject awg{{QStringLiteral("last_config"), QString::fromUtf8(QJsonDocument(last).toJson())},
                    {QStringLiteral("isThirdPartyConfig"), true}};
    QJsonObject c{{QStringLiteral("container"), QStringLiteral("amnezia-awg")}, {QStringLiteral("awg"), awg}};
    return QJsonObject{{QStringLiteral("containers"), QJsonArray{c}},
                       {QStringLiteral("defaultContainer"), QStringLiteral("amnezia-awg")},
                       {QStringLiteral("description"), QStringLiteral("Мой сервер NL #1")},
                       {QStringLiteral("dns1"), QStringLiteral("9.9.9.9")},
                       {QStringLiteral("hostName"), QStringLiteral("vpn.example.com")}};
}

} // namespace

class TestImport : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void nativeConfigWithDnsPlaceholders()
    {
        const QString conf = QStringLiteral("[Interface]\nPrivateKey = %1\nAddress = 10.8.1.5/32\n"
                                            "DNS = $PRIMARY_DNS, $SECONDARY_DNS\nJc = 4\nH1 = 1234\n\n"
                                            "[Peer]\nPublicKey = %2\nAllowedIPs = 0.0.0.0/0\n"
                                            "Endpoint = vpn.example.com:47213\n").arg(kPriv, kPub);
        const auto r = AmneziaKey::decode(makeKey(container({{QStringLiteral("config"), conf}})));
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(r.config.contains(QLatin1String("DNS = 9.9.9.9, 1.0.0.1")));
        QVERIFY(r.config.contains(QLatin1String("Jc = 4")));
        QVERIFY(AwgKeys::isValidTunnelName(r.suggestedName));
        QCOMPARE(r.suggestedName, QStringLiteral("NL_1"));
    }

    void fieldsOnlyConfig()
    {
        const QJsonObject last{{QStringLiteral("client_priv_key"), kPriv},
                               {QStringLiteral("client_ip"), QStringLiteral("10.8.1.7")},
                               {QStringLiteral("server_pub_key"), kPub},
                               {QStringLiteral("psk_key"), kPub},
                               {QStringLiteral("hostName"), QStringLiteral("2001:db8::1")},
                               {QStringLiteral("port"), 51820},
                               {QStringLiteral("mtu"), QStringLiteral("1376")},
                               {QStringLiteral("Jc"), QStringLiteral("6")},
                               {QStringLiteral("S1"), QStringLiteral("70")},
                               {QStringLiteral("allowed_ips"), QJsonArray{QStringLiteral("0.0.0.0/0")}}};
        const auto r = AmneziaKey::decode(makeKey(container(last)));
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(r.config.contains(QLatin1String("Address = 10.8.1.7/32")));
        QVERIFY(r.config.contains(QLatin1String("Endpoint = [2001:db8::1]:51820")));
        QVERIFY(r.config.contains(QLatin1String("PresharedKey = ") + kPub));
        QVERIFY(r.config.contains(QLatin1String("S1 = 70")));
        QVERIFY(r.config.contains(QLatin1String("MTU = 1376")));
    }

    void rejectsUnsupportedKeys()
    {
        QVERIFY(!AmneziaKey::decode(makeKey({{QStringLiteral("api_key"), QStringLiteral("x")}})).ok);
        QJsonObject admin{{QStringLiteral("hostName"), QStringLiteral("h")},
                          {QStringLiteral("userName"), QStringLiteral("root")},
                          {QStringLiteral("password"), QStringLiteral("p")},
                          {QStringLiteral("containers"), QJsonArray{}}};
        const auto r = AmneziaKey::decode(makeKey(admin));
        QVERIFY(!r.ok);
        QVERIFY(r.error.contains(QLatin1String("administration")));
        QVERIFY(!AmneziaKey::decode(QStringLiteral("vpn://not-a-key")).ok);
        QVERIFY(!AmneziaKey::decode(QString()).ok);
    }

    void wrappedKeyAndPlainConfig()
    {
        const QString conf = QStringLiteral("[Interface]\nPrivateKey = %1\n").arg(kPriv);
        QString key = makeKey(container({{QStringLiteral("config"), conf}}));
        key.insert(40, QStringLiteral("\n  ")); // pasted from a messenger
        QVERIFY(AmneziaKey::decode(key).ok);
        const auto plain = AmneziaKey::decode(conf);
        QVERIFY(plain.ok);
        QVERIFY(plain.config.startsWith(QLatin1String("[Interface]")));
    }

    void names()
    {
        QCOMPARE(AwgKeys::sanitizeTunnelName(QStringLiteral("  ../etc/passwd ")), QStringLiteral("etc_passwd"));
        QCOMPARE(AwgKeys::sanitizeTunnelName(QStringLiteral("Германия")), QStringLiteral("awg0"));
        QVERIFY(AwgKeys::sanitizeTunnelName(QStringLiteral("a-very-long-tunnel-name-here")).size() <= 15);
        QVERIFY(!AwgKeys::isValidTunnelName(QStringLiteral("..")));
        QCOMPARE(AwgKeys::canonicalKey(false, QStringLiteral("jMiN")), QStringLiteral("Jmin"));
        QCOMPARE(AwgKeys::canonicalKey(true, QStringLiteral("presharedkey")), QStringLiteral("PresharedKey"));
        QVERIFY(AwgKeys::canonicalKey(true, QStringLiteral("Jc")).isEmpty());
        QVERIFY(AwgKeys::isBase64Key(kPriv));
        QVERIFY(!AwgKeys::isBase64Key(kPriv.left(43) + QLatin1Char('A')));
    }

    void zipRoundTrip()
    {
        QList<ZipArchive::Entry> in{{QStringLiteral("home.conf"), QByteArray("[Interface]\n").repeated(200)},
                                    {QStringLiteral("work.conf"), QByteArray("x")},
                                    {QStringLiteral("empty.conf"), QByteArray()}};
        const QByteArray zip = ZipArchive::write(in);
        QList<ZipArchive::Entry> out;
        QString err;
        QVERIFY2(ZipArchive::read(zip, &out, &err), qPrintable(err));
        QCOMPARE(out.size(), 3);
        QCOMPARE(out.at(0), in.at(0));
        QCOMPARE(out.at(1), in.at(1));
        QCOMPARE(out.at(2), in.at(2));

        QByteArray corrupt = zip;
        corrupt[40] = char(corrupt[40] ^ 0x55);
        QVERIFY(!ZipArchive::read(corrupt, &out, &err));
        QVERIFY(!ZipArchive::read(QByteArray("PK\x03\x04garbage"), &out, &err));
    }
};

QTEST_GUILESS_MAIN(TestImport)
#include "tst_import.moc"
