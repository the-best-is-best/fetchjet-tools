#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p build
case "$(uname)" in
  Linux) set -- linux.cpp $(pkg-config --cflags --libs webkit2gtk-4.1) ;;
  Darwin) set -- mac.mm -mmacosx-version-min=12.0 -fobjc-arc -framework Cocoa -framework WebKit ;;
  *) exit 2 ;;
esac
for target in FetchJetBrowser fixture; do
  flag=""
  if [ "$target" = fixture ]; then flag="-DFJ_LOCAL_TEST"; fi
  c++ -std=c++20 -Wall -Wextra -Werror -O1 $flag "$@" -o "build/$target"
done
