#include <iostream>

int main() {
    // Deliberately failing check: this executable is a negative harness self-test.
    const bool intentionally_false = false;
    if (!intentionally_false) {
        std::cerr << "EXPECTED FAILURE: negative self-test\n";
        return 1;
    }
    return 0;
}
