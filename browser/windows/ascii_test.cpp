#include "ascii.h"
#include "contract.h"

#include <iostream>
#include <string>

using namespace fjbrowser;

namespace {
int checks = 0;
int failures = 0;

void check(bool condition, const char* what) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}
} // namespace

int main() {
    check(ascii_text(L"", capacity).empty(), "empty input yields empty output");

    check(ascii_text(std::wstring(1, wchar_t(31)), capacity).empty(), "reject 31");
    check(ascii_text(std::wstring(1, wchar_t(32)), capacity) == " ", "accept 32");
    check(ascii_text(std::wstring(1, wchar_t(126)), capacity) == "~", "accept 126");
    check(ascii_text(std::wstring(1, wchar_t(127)), capacity).empty(), "reject 127");
    check(ascii_text(std::wstring(1, wchar_t(0)), capacity).empty(), "reject NUL");

    check(ascii_text(L"\u00e9", capacity).empty(), "reject non-ASCII BMP U+00E9");
    check(ascii_text(L"\u65e5", capacity).empty(), "reject non-ASCII BMP U+65E5");
    check(ascii_text(L"\U0001F600", capacity).empty(), "reject astral U+1F600");

    const std::string max_ok(capacity, 'A');
    const std::wstring max_wide(max_ok.begin(), max_ok.end());
    check(ascii_text(max_wide, capacity) == max_ok, "accept exactly capacity chars");
    check(ascii_text(std::wstring(capacity + 1, L'A'), capacity).empty(), "reject capacity+1 chars");

    check(ascii_text(L"ok\u00e9", capacity).empty(), "valid prefix then invalid char rejected");
    check(ascii_text(L"ok\x7f", capacity).empty(), "valid prefix then 127 rejected");

    const std::wstring mixed = L"AZaz09 !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
    std::string expected;
    for (wchar_t c : mixed) expected.push_back(static_cast<char>(c));
    check(ascii_text(mixed, capacity) == expected, "printable ASCII round-trips byte-for-byte");
    check(ascii_text(mixed, mixed.size()) == expected, "exact limit accepted");

    std::cout << "checks=" << checks << " failures=" << failures << '\n';
    return failures == 0 ? 0 : 1;
}
