// SPDX-License-Identifier: GPL-3.0-or-later
#include "DocumentFormat.h"
#include "Scintilla.h"

#include <QByteArray>
#include <cstdio>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); return 1; \
} } while (false)

int main()
{
    const auto empty = DocumentFormat::detect({});
    CHECK(empty.eolMode == -1 && !empty.mixedEols() && !empty.mixedIndentation(4));
    CHECK(empty.spaceWidth == 0 && !empty.prefersTabs());
    const auto plain = DocumentFormat::detect("key\tvalue\n \t \n \n\t\nlast\tcolumn");
    CHECK(plain.spaceLines == 0 && plain.tabLines == 0 && !plain.mixedIndentation(4));
    CHECK(plain.eolMode == SC_EOL_LF && plain.lf == 4 && !plain.mixedEols());

    CHECK(DocumentFormat::detect("root\n  one\n    two\n    three\nend").spaceWidth == 2);
    CHECK(DocumentFormat::detect("a\r\n   b\r\n      c").spaceWidth == 3);
    CHECK(DocumentFormat::detect("a\n    b\n        c\n    d\nx").spaceWidth == 4);
    CHECK(DocumentFormat::detect("a\n        eight\n                more").spaceWidth == 8);
    CHECK(DocumentFormat::detect("root\n a\n b\n c").spaceWidth == 0);
    CHECK(DocumentFormat::detect("title\n       note\nend\n").spaceWidth == 0);
    CHECK(DocumentFormat::detect("root:\n  key: value").spaceWidth == 2);
    CHECK(DocumentFormat::detect("root\n  a\n     b").spaceWidth == 0);
    CHECK(DocumentFormat::detect("a\n  a\n    b\n               c\n  d\nend").spaceWidth == 2);
    const auto tabs = DocumentFormat::detect("a\n\tb\n\t\tc\n\t  d");
    CHECK(tabs.prefersTabs() && !tabs.mixedIndentation(4) && tabs.mixedIndentation(2));
    CHECK(tabs.tabLines == 3 && tabs.spaceWidth == 0);
    CHECK(DocumentFormat::detect(" \tx").mixedIndentation(4));
    CHECK(DocumentFormat::detect("\t    x").mixedIndentation(4));
    const auto mixed = DocumentFormat::detect("    a\n\tb");
    CHECK(mixed.mixedIndentation(4) && !mixed.prefersTabs() && !mixed.spaceWidth);
    CHECK(DocumentFormat::detect("    a\n\tb\n\tc\n\td").prefersTabs());

    CHECK(DocumentFormat::detect("a\r\nb\n").eolMode == SC_EOL_CRLF);
    CHECK(DocumentFormat::detect("a\nb\r\n").eolMode == SC_EOL_LF);
    CHECK(DocumentFormat::detect("a\rb\r").eolMode == SC_EOL_CR);
    const QByteArray longText = "a\r\nb\r\nc\r\n" + QByteArray(20000, 'x') + "\n\n\n\n\tz";
    const auto tail = DocumentFormat::detect(longText);
    CHECK(tail.crlf == 3 && tail.lf == 4 && tail.mixedEols() && tail.eolMode == SC_EOL_LF);
    CHECK(tail.prefersTabs());

    // Every possible Scintilla gap, including inside CRLF and indentation.
    constexpr char bytes[] = "ab\0cd\r\n  x\n    y\r\n \tz\r";
    const QByteArrayView input(bytes, sizeof(bytes) - 1);
    for (qsizetype i = 0; i <= input.size(); ++i) {
        const auto f = DocumentFormat::detect(input.first(i), input.sliced(i));
        CHECK(f.crlf == 2 && f.lf == 1 && f.cr == 1 && f.eolMode == SC_EOL_CRLF);
        CHECK(f.spaceWidth == 2 && f.spaceLines == 2 && f.irregularLines == 1);
        CHECK(f.mixedIndentation(4) && f.mixedEols());
    }
    return 0;
}
