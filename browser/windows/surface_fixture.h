#pragma once
#include <shlwapi.h>

inline HRESULT fixture_response(ICoreWebView2Environment *env,
                                ICoreWebView2WebResourceRequestedEventArgs *args, int tab) {
    Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> response;
    Microsoft::WRL::ComPtr<IStream> data;
    COREWEBVIEW2_WEB_RESOURCE_CONTEXT kind{};
    if (FAILED(args->get_ResourceContext(&kind))) return E_FAIL;
    bool file = tab == 2 && kind == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT;
    constexpr char body[] = "<html><title>FetchJet test</title></html>";
    data.Attach(SHCreateMemStream(reinterpret_cast<const BYTE *>(body), sizeof(body)-1));
    auto headers = file ? L"Content-Type: application/octet-stream\r\nContent-Disposition: attachment; filename=\"file.bin\"\r\n"
                        : L"Content-Type: text/html\r\n";
    if (!data || FAILED(env->CreateWebResourceResponse(data.Get(), 200, L"OK", headers, &response))) return E_FAIL;
    return args->put_Response(response.Get());
}
