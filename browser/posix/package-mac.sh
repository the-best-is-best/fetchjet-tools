#!/bin/sh
set -eu
cd "$(dirname "$0")"
[ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ] || exit 2
version="$1"
printf '%s\n' "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' || exit 2
out="$(mktemp -d "$PWD/build/private-XXXXXXXX")"
app="$out/root/FetchJetBrowser.app"
mkdir -p "$app/Contents/MacOS"
install -m 755 build/FetchJetBrowser "$app/Contents/MacOS/FetchJetBrowser"
plist="$app/Contents/Info.plist"
plutil -create xml1 "$plist"
plutil -insert CFBundleIdentifier -string com.michelle.raouf.fetchjet.browser "$plist"
plutil -insert CFBundleExecutable -string FetchJetBrowser "$plist"
plutil -insert CFBundleName -string FetchJetBrowser "$plist"
plutil -insert CFBundlePackageType -string APPL "$plist"
plutil -insert CFBundleShortVersionString -string "$version" "$plist"
plutil -insert CFBundleVersion -string "$version" "$plist"
plutil -insert LSMinimumSystemVersion -string 12.0 "$plist"
plutil -lint "$plist"
pkgbuild --analyze --root "$out/root" "$out/components.plist"
plutil -replace 0.BundleIsRelocatable -bool NO "$out/components.plist"
pkgbuild --root "$out/root" --component-plist "$out/components.plist" --ownership recommended \
    --identifier com.michelle.raouf.fetchjet.browser.pkg --version "$version" \
    --install-location /Library/FetchJetTools/Browser-v1 "$out/FetchJetBrowser-arm64.pkg"
pkgutil --payload-files "$out/FetchJetBrowser-arm64.pkg"
printf 'Private unsigned package for inspection only %s\n' "$out"
