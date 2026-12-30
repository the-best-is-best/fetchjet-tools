# FetchJet Browser for Windows x64

This is a private source candidate. It adds one foreground WebView2 child to a matching FetchJet desktop host. The host owns the toolbar and the final Add dialog. The helper owns the child HWND, navigation buttons and up to eight private WebView2 controllers. Never run the helper standalone. It requires the host's inherited mapping, matching parent PID and a job. There is no listener, launcher shortcut, automatic update, installer, release workflow or browser runtime here.

## Isolated build and review

Use modern Windows x64, a Visual Studio x64 developer shell with a Windows 10/11 SDK, CMake 3.21+, and an already approved, unpacked Microsoft.Web.WebView2 SDK. Review 1.0.2903.40 as the candidate API baseline. Record and verify the exact SDK provenance and digest before building. Do not fetch anything from this build. Run from the tools checkout, with FJ_WEBVIEW2_SDK pointing at the local package root and a fresh output directory outside the source and Setup trees.

~~~powershell
cmake -S browser/windows -B ..\browser-build -G "Visual Studio 18 2026" -A x64 "-DFJ_WEBVIEW2_SDK=$env:FJ_WEBVIEW2_SDK"
cmake --build ..\browser-build --config Release --target FetchJetBrowser
dumpbin /headers /dependents ..\browser-build\Release\FetchJetBrowser.exe
~~~

Review the x64 GUI image, static CRT and static WebView2 loader compatibility, CFG, ASLR, NX, System32 dependent-load flags and every import. Reject extra DLLs, an external loader, app-local CRT, a bootstrapper or a fixed runtime. Check redistribution rights and notices with the owner before distribution. The SDK and loader are subject to their own terms. Reusing source from FetchJet across repositories also needs owner review. No license acceptance, signing authority or release approval is included here.

Use the system [Evergreen runtime](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution) only. The minimum version check is an API floor. Require an actively serviced runtime. Reject preview channels and overrides. Browser policy presence can conservatively disable the tool. Never weaken machine policy. Follow [WebView2 security guidance](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/security).

## Package boundary

A future approved release uses an immutable browser-MAJOR.MINOR.PATCH-BUILD tag. Its Windows x64 asset is the single final FetchJetBrowser.exe. Distribute the detached FetchJetBrowser.exe.sig and reviewed license notices separately. First Authenticode sign and timestamp with the approved publisher. Independently verify that identity and trust chain. Then use the existing FetchJet ECDSA P-256 release process on the final EXE bytes. Keep signing material out of this repository and build. Never sign a mutable manifest in place of the executable.

After both signatures, an authorized reviewer can run the following from the tools root with a trusted matching app source checkout. Supply the actual tag. No release has been assigned.

~~~powershell
signtool verify /pa /all /v ..\browser-build\Release\FetchJetBrowser.exe
python -B browser/windows/inventory.py ..\FetchJet $env:REVIEWED_TAG ..\browser-build\Release\FetchJetBrowser.exe
~~~

The inventory script checks basic PE structure and verifies the detached signature with OpenSSL against the app's public keys. It emits candidate data for review. It does not validate Authenticode, authorize installation, publish, or modify pins. Compare the final digest, exact size, app version, immutable tag and ABI independently. The host enforces an 8 MiB ceiling. No binary size has been measured. Approval requires Windows acceptance in the host patch, including signature rejection and the protected installation path. No fallback to PATH, a DLL, app home or the current directory.

## Two-asset release contract (not enabled until approved)

The direct FetchJet Browser entry can offer a download only after the app pins
both the final helper and a separately reviewed installer. Choose a signed
native EXE installer when its protected per-machine install and uninstall path
has been accepted; a signed MSI is an optional alternative, not a new runtime
dependency. Use the exact installer name `FetchJetBrowserSetup.exe` or
`FetchJetBrowserSetup.msi`. The installer must install the exact final signed
helper solely at Program Files x64 / FetchJetTools / Browser-v1 /
FetchJetBrowser.exe. Reject reparse points, user-writable or inherited unsafe
ACLs, extra binaries, silent elevation, and replacement while the helper is
running. Do not touch the main application or its profile.

Release CI must pin the reviewed source revision and Microsoft-signed SDK
package digest, verify the ABI header against the matching app commit, build
the helper, Authenticode-sign and timestamp it with the approved trusted
publisher, then build the installer using those exact final helper bytes.
Independently verify the installed helper digest and the protected path and
uninstall behavior on a disposable Windows fixture (no live user install).
Authenticode-sign and timestamp the final installer with that same approved
publisher. Apply the app's existing ECDSA P-256 release process to **both**
final signed files. Do not move signing keys into this repository or runner
logs; use the approved app release environment and signing service, which
must explicitly authorize this helper and installer.

The final private review gate takes both signed assets and the approved
publisher certificate SHA-256. It rejects wrong publisher, missing timestamp,
invalid Authenticode, malformed EXE/MSI envelope, and invalid detached app
signature. The output is candidate manifest data, **not** release approval.

~~~powershell
pwsh -File browser/windows/review-release.ps1 -App ..\FetchJet -Tag $ReviewedTag `
  -Browser $FinalBrowserExe -Installer $FinalInstaller `
  -PublisherSha256 $ApprovedPublisherCertSha256 -SignTool $ApprovedSignTool
~~~

Only after the exact installed acceptance and review gate pass, publish the
two immutable final assets, their detached signatures and reviewed notices
to the existing FetchJet Tools release. Only then review the app pin for that
exact manifest/tag/host version/ABI. The app downloads the pinned signed
installer only after user consent, verifies size/hash/detached signature
before revealing it, and never executes or elevates it. The user runs setup
and confirms Windows; the next (+) independently verifies the protected
installed helper and Authenticode chain. No trusted publisher, signed
installer, or approved release means no install offer.

## Portable checks

~~~sh
g++ -std=c++20 -Wall -Wextra -Werror -pedantic -O2 browser/windows/contract_test.cpp -o /tmp/fj-tool && /tmp/fj-tool
python3 -B browser/windows/inventory_test.py ../FetchJet
~~~

Keep contract.h byte-identical to the host copy. A wire change requires a new ABI, host review and a new immutable release. The contract is local to one process launch. The child returns at most one same-site link for host review, never a command or a saved file.
