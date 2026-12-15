#include "SearchText.h"

#include <QDebug>

int main()
{
    int failures = 0;
    const auto check = [&](bool ok, const char *name) {
        if (!ok) {
            qCritical() << name;
            ++failures;
        }
    };

    using SearchText::expand;
    check(expand(QStringLiteral("\\r\\n\\t")) == QStringLiteral("\r\n\t"), "extended controls");
    check(expand(QStringLiteral("\\\\n")) == QStringLiteral("\\n"), "literal backslash");
    check(expand(QStringLiteral("a\\0b")) == QStringLiteral("a\0b"), "embedded NUL");
    check(expand(QStringLiteral("\\q\\")) == QStringLiteral("\\q\\"), "unknown and trailing escapes");

    const auto newline = SearchText::expression(QStringLiteral("\\r\\n"), true).match(QStringLiteral("a\r\nb"));
    check(newline.hasMatch() && expand(QStringLiteral("\\r\\n\\r\\n"), &newline) == QStringLiteral("\r\n\r\n"),
          "double CRLF");
    const auto context = SearchText::expression(QStringLiteral("(?<=abc)(\\d+)(x)"), true)
                             .match(QStringLiteral("abc123x"));
    check(context.hasMatch() && expand(QStringLiteral("\\2\\r\\n\\1"), &context) == QStringLiteral("x\r\n123"),
          "lookbehind and reordered groups");
    check(expand(QStringLiteral("\\\\1"), &context) == QStringLiteral("\\1"), "escaped capture reference");
    const auto raw = SearchText::expression(QStringLiteral("(.+)"), true).match(QStringLiteral("\\n"));
    check(expand(QStringLiteral("\\1"), &raw) == QStringLiteral("\\n"), "literal capture contents");

    auto matches = SearchText::expression(QStringLiteral("(?=a)|\\z"), true).globalMatch(QStringLiteral("aa"));
    int count = 0;
    while (matches.hasNext() && count < 4) {
        const auto match = matches.next();
        check(match.capturedStart() == count, "zero-width position");
        ++count;
    }
    check(count == 3, "zero-width progress through EOF");
    return failures ? 1 : 0;
}
