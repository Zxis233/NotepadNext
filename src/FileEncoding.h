#pragma once

#include <QByteArray>
#include <QString>

namespace FileEncoding {
// Values are persisted in sessions. Auto is a request, Unknown is a raw-byte
// preview. Neither is a valid output encoding or file history entry.
enum Type { Unknown = -2, Auto = -1, Utf8 = 0, Utf8Bom, Utf16LE, Utf16BE, Gbk, ShiftJis };

bool isValid(int value);
QString name(Type encoding);
bool decode(const QByteArray &bytes, Type requested, QByteArray &utf8,
            Type &detected, QString &error);
bool encode(const QByteArray &utf8, Type encoding, QByteArray &bytes, QString &error);
}
