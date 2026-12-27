// SPDX-License-Identifier: GPL-3.0-or-later
#include "DocumentFormat.h"

#include "Scintilla.h"

#include <algorithm>
#include <array>

bool DocumentFormat::mixedIndentation(int tabWidth) const
{
    // A tab followed by less than a tab stop of padding is normal alignment.
    return irregularLines || (spaceLines && tabLines) || (tabWidth > 0 && maxTabPadding >= tabWidth);
}

DocumentFormat DocumentFormat::detect(QByteArrayView first, QByteArrayView second)
{
    DocumentFormat result;
    std::array<qsizetype, 9> steps{};
    qsizetype previous = 0;
    qsizetype spaces = 0;
    bool hasTab = false;
    bool spaceBeforeTab = false;
    bool inIndent = true;
    bool pendingCr = false;
    int firstEol = -1;

    auto countEol = [&](int mode, qsizetype &count) {
        if (firstEol == -1)
            firstEol = mode;
        ++count;
    };

    // Keep the prefix and CR state across the gap. Only the first content byte
    // commits a line, so blank lines and whitespace inside text never vote.
    for (const auto part : {first, second}) {
        for (char ch : part) {
            if (pendingCr) {
                pendingCr = false;
                if (ch == '\n') {
                    countEol(SC_EOL_CRLF, result.crlf);
                    continue;
                }
                countEol(SC_EOL_CR, result.cr);
            }
            if (ch == '\r' || ch == '\n') {
                pendingCr = ch == '\r';
                if (!pendingCr)
                    countEol(SC_EOL_LF, result.lf);
                inIndent = true;
                spaces = 0;
                hasTab = spaceBeforeTab = false;
            }
            else if (inIndent) {
                if (ch == ' ') {
                    ++spaces;
                    continue;
                }
                if (ch == '\t') {
                    hasTab = true;
                    spaceBeforeTab |= spaces != 0;
                    continue;
                }
                inIndent = false;
                if (hasTab) {
                    if (spaceBeforeTab)
                        ++result.irregularLines;
                    else {
                        ++result.tabLines;
                        result.maxTabPadding = std::max(result.maxTabPadding, spaces);
                    }
                    previous = 0;
                }
                else {
                    if (spaces)
                        ++result.spaceLines;
                    // A nested block may have many lines at the same depth.
                    // Vote on changes of depth instead of the most common depth.
                    const auto delta = qAbs(spaces - previous);
                    if (delta >= 2 && delta <= 8)
                        ++steps[delta];
                    previous = spaces;
                }
            }
        }
    }
    if (pendingCr)
        countEol(SC_EOL_CR, result.cr);

    const auto most = std::max({result.crlf, result.lf, result.cr});
    if (most) {
        if ((firstEol == SC_EOL_CRLF && result.crlf == most) ||
            (firstEol == SC_EOL_LF && result.lf == most) ||
            (firstEol == SC_EOL_CR && result.cr == most))
            result.eolMode = firstEol;
        else
            result.eolMode = result.crlf == most ? SC_EOL_CRLF : result.lf == most ? SC_EOL_LF : SC_EOL_CR;
    }

    // Ignore isolated alignment offsets. Prefer the smaller step when larger
    // jumps are multiples of it (e.g. leaving two nested blocks at once).
    const auto best = std::max_element(steps.begin() + 2, steps.end());
    if (*best && result.spaceLines >= 2 * (result.tabLines + result.irregularLines)) {
        const int width = int(best - steps.begin());
        qsizetype compatible = 0;
        qsizetype other = 0;
        for (int i = 2; i <= 8; ++i) {
            if (i % width == 0)
                compatible += steps[i];
            else
                other += steps[i];
        }
        // A lone unusual offset (e.g. an aligned argument) is weak evidence.
        if (compatible > other && (width == 2 || width == 4 || result.spaceLines >= 2))
            result.spaceWidth = width;
    }
    return result;
}
