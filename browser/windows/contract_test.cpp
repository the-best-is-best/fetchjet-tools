#include "policy.h"
#include <cassert>
#include <iostream>
using namespace fjbrowser;
int main() {
    const std::string site = "https://public.example";
    const std::string file = site + "/file";
    for (auto bad : {"http://public.example", "https://user@public.example", "https://127.0.0.1",
                     "https://0x7f.0x1", "https://[::1]", "https://localhost", "https://a.localhost",
                     "https://a.local", "https://Public.example", "https://x..com", "https://x.net:443/",
                     "https://a.app:444", "https://public.example\\@site", "https://a.b/\n",
                     "https://a.b/ ", "data:text/html,x", "file:///tmp/x", "javascript:1"})
        assert(origin(bad).empty());
    assert(origin(site + std::string(capacity, 'a')).empty());
    assert(origin(site + "/?x=1") == site);
    assert(!supported("") && !supported("131.0.2903.39") && supported("131.0.2903.40"));
    assert(!supported("131.0.2903.40 beta") && !supported("999999999999.1.2.3"));
    assert(supported("150.1.2.3"));
    Navigation nav(site);
    assert(nav.start(site + "/", 1, false, false));
    assert(!nav.get("POST", site) && !nav.get("GET", "https://other.example/"));
    nav.completed(1);
    assert(!nav.attachment(site + "/"));
    assert(!nav.start(file, 2, false, false));
    assert(!nav.start(file, 3, true, true));
    assert(!nav.start("https://other.example/file", 4, true, false));
    for (auto suffix : {"?token=1", "#part"}) {
        Navigation n(site);
        assert(n.start(file + suffix, 1, true, false) && !n.attachment(file + suffix));
    }
    assert(nav.start(file, 5, true, false));
    assert(!nav.attachment(site + "/other") && !nav.attachment(file));
    assert(nav.start(file, 6, true, false));
    nav.completed(5);
    assert(nav.attachment(file) && !nav.attachment(file));
    assert(!nav.start(file, 6, true, false));
    nav.revoke();
    assert(!nav.get("GET", file) && !nav.start(file, 7, true, false));
    std::cout << "PASS browser policy, runtime floor, cancellation, one-shot attachment\n";
}
