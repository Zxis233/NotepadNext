#include "FileEncoding.h"

#include <QObject>
#include <QTextCodec>

#include <CharDistribution.h>
#include <uchardet.h>

#include <algorithm>
#include <memory>

namespace {
QByteArray bom(FileEncoding::Type encoding)
{
    switch (encoding) {
    case FileEncoding::Utf8Bom: return QByteArray::fromHex("efbbbf");
    case FileEncoding::Utf16LE: return QByteArray::fromHex("fffe");
    case FileEncoding::Utf16BE: return QByteArray::fromHex("feff");
    default: return {};
    }
}

QTextCodec *codec(FileEncoding::Type encoding)
{
    switch (encoding) {
    case FileEncoding::Utf8:
    case FileEncoding::Utf8Bom: return QTextCodec::codecForName("UTF-8");
    case FileEncoding::Utf16LE: return QTextCodec::codecForName("UTF-16LE");
    case FileEncoding::Utf16BE: return QTextCodec::codecForName("UTF-16BE");
    case FileEncoding::Gbk: return QTextCodec::codecForName("GBK");
    case FileEncoding::ShiftJis: return QTextCodec::codecForName("Shift_JIS");
    default: return nullptr;
    }
}

// The universal detector normally needs more than four frequent characters.
// For short Chinese text, use the same frequency model with a stricter byte
// pattern: common GB2312 ideographs and punctuation, plus ASCII.
bool likelyShortChinese(const QByteArray &bytes)
{
    GB2312DistributionAnalysis distribution;
    distribution.Reset(PR_TRUE);
    int ideographs = 0;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        if (lead < 0x80)
            continue;
        if (++i == bytes.size())
            return false;
        const auto trail = static_cast<unsigned char>(bytes[i]);
        if (trail < 0xa1 || trail > 0xfe)
            return false;
        if (lead == 0xa1 || lead == 0xa3)
            continue;
        if (lead < 0xb0 || lead > 0xd7 || ++ideographs > 16)
            return false;
        distribution.HandleOneChar(bytes.constData() + i - 1, 2);
    }
    return ideographs >= 4 && distribution.GetConfidence() >= 0.90f;
}

FileEncoding::Type guessLegacyEncoding(const QByteArray &bytes)
{
    if (bytes.contains('\0'))
        return FileEncoding::Unknown;

    // Bound the statistical pass, but check the entire file before accepting it.
    const auto first = std::find_if(bytes.cbegin(), bytes.cend(), [](char c) {
        return static_cast<unsigned char>(c) >= 0x80;
    });
    const auto size = std::min<qsizetype>(bytes.cend() - first, 256 * 1024);
    std::unique_ptr<uchardet, decltype(&uchardet_delete)> detector(uchardet_new(), uchardet_delete);
    if (!size || !detector || uchardet_handle_data(detector.get(), first, size) != 0)
        return FileEncoding::Unknown;
    uchardet_data_end(detector.get());
    const QByteArray guess(uchardet_get_charset(detector.get()));
    if (guess == "SHIFT_JIS")
        return FileEncoding::ShiftJis;
    // uchardet reports GB18030 for the entire family. Only accept the GBK subset.
    if (guess == "GB18030" || guess == "GBK" || guess == "GB2312")
        return FileEncoding::Gbk;
    if ((guess.isEmpty() || guess.startsWith("ISO-8859-") || guess.startsWith("WINDOWS-") ||
         guess == "KOI8-R") && likelyShortChinese(bytes))
        return FileEncoding::Gbk;
    return FileEncoding::Unknown;
}

bool decodeLegacy(const QByteArray &bytes, FileEncoding::Type encoding, QByteArray &utf8)
{
    QTextCodec *candidate = codec(encoding);
    if (!candidate)
        return false;
    QTextCodec::ConverterState input(QTextCodec::IgnoreHeader);
    const QString text = candidate->toUnicode(bytes.constData(), bytes.size(), &input);
    if (input.invalidChars || input.remainingChars)
        return false;
    QTextCodec::ConverterState output(QTextCodec::IgnoreHeader);
    if (candidate->fromUnicode(text.constData(), text.size(), &output) != bytes ||
        output.invalidChars || output.remainingChars)
        return false;
    utf8 = text.toUtf8();
    return true;
}
}

bool FileEncoding::isValid(int value)
{
    return value >= Utf8 && value <= ShiftJis;
}

QString FileEncoding::name(Type encoding)
{
    switch (encoding) {
    case Unknown: return QObject::tr("Unknown encoding");
    case Utf8: return QStringLiteral("UTF-8");
    case Utf8Bom: return QStringLiteral("UTF-8 BOM");
    case Utf16LE: return QStringLiteral("UTF-16 LE BOM");
    case Utf16BE: return QStringLiteral("UTF-16 BE BOM");
    case Gbk: return QStringLiteral("GBK");
    case ShiftJis: return QStringLiteral("Shift_JIS");
    default: return QString();
    }
}

bool FileEncoding::decode(const QByteArray &bytes, Type requested, QByteArray &utf8,
                          Type &detected, QString &error)
{
    error.clear();
    // Reopening a BOM-less UTF-8 file does not add a BOM. That is a
    // conversion, and must go through the output-encoding/dirty-state path.
    detected = requested == Auto || requested == Utf8Bom ? Utf8 : requested;
    int offset = 0;
    // Reject UTF-32 before its LE signature can be mistaken for UTF-16.
    if (bytes.startsWith(QByteArray::fromHex("fffe0000")) ||
        bytes.startsWith(QByteArray::fromHex("0000feff"))) {
        error = QObject::tr("UTF-32 files are not supported.");
        return false;
    }
    for (Type type : {Utf8Bom, Utf16LE, Utf16BE}) {
        const QByteArray signature = bom(type);
        if (bytes.startsWith(signature)) {
            detected = type;
            offset = signature.size();
            break;
        }
    }
    // Keep valid UTF-8 in its original storage. In particular, don't allocate
    // a full UTF-16 string just to validate a large file and convert it back.
    if (detected == Utf8 || detected == Utf8Bom) {
        if (QByteArrayView(bytes).sliced(offset).isValidUtf8()) {
            utf8 = offset ? bytes.sliced(offset) : bytes;
            return true;
        }
        if (requested == Auto && offset == 0) {
            detected = guessLegacyEncoding(bytes);
            if (detected == Unknown || !decodeLegacy(bytes, detected, utf8)) {
                detected = Unknown;
                utf8 = bytes;
            }
            return true;
        }
        error = QObject::tr("The file contains invalid or incomplete %1 data.").arg(name(detected));
        return false;
    }
    QTextCodec *decoder = codec(detected);
    if (!decoder) {
        error = QObject::tr("The %1 codec is not available.").arg(name(detected));
        return false;
    }
    QTextCodec::ConverterState state(QTextCodec::IgnoreHeader);
    const QString text = decoder->toUnicode(bytes.constData() + offset, bytes.size() - offset, &state);
    if (state.invalidChars || state.remainingChars) {
        error = QObject::tr("The file contains invalid or incomplete %1 data.").arg(name(detected));
        return false;
    }
    utf8 = text.toUtf8();
    return true;
}

bool FileEncoding::encode(const QByteArray &utf8, Type encoding, QByteArray &bytes, QString &error)
{
    error.clear();
    if (encoding == Unknown) {
        error = QObject::tr("Unknown encoding. Reopen the file with its original encoding before saving.");
        return false;
    }
    if ((encoding == Utf8 || encoding == Utf8Bom) && utf8.isValidUtf8()) {
        bytes = encoding == Utf8 ? utf8 : bom(encoding) + utf8;
        return true;
    }
    QTextCodec *encoder = codec(encoding);
    QTextCodec *utf8Codec = codec(Utf8);
    if (!encoder || !utf8Codec) {
        error = QObject::tr("The %1 codec is not available.").arg(name(encoding));
        return false;
    }
    QTextCodec::ConverterState inputState(QTextCodec::IgnoreHeader);
    const QString text = utf8Codec->toUnicode(utf8.constData(), utf8.size(), &inputState);
    if (inputState.invalidChars || inputState.remainingChars) {
        error = QObject::tr("The document is not valid UTF-8. Use Encoding > Reopen with Encoding to select its original encoding before saving.");
        return false;
    }
    QTextCodec::ConverterState outputState(QTextCodec::IgnoreHeader);
    const QByteArray encoded = encoder->fromUnicode(text.constData(), text.size(), &outputState);
    // Also reject mappings which encode but change characters on reopening.
    QTextCodec::ConverterState roundTripState(QTextCodec::IgnoreHeader);
    const QString roundTrip = encoder->toUnicode(encoded.constData(), encoded.size(), &roundTripState);
    if (outputState.invalidChars || outputState.remainingChars ||
        roundTripState.invalidChars || roundTripState.remainingChars || roundTrip != text) {
        error = QObject::tr("Some characters cannot be saved losslessly as %1. Choose a Unicode encoding instead.").arg(name(encoding));
        return false;
    }
    bytes = bom(encoding) + encoded;
    return true;
}
