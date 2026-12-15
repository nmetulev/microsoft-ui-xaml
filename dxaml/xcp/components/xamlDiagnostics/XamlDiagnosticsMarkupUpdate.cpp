// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

// IXamlMarkupUpdateService (XamlOM.WinUI.idl): lets the diagnostics tool this instance is sited with give the app new
// compiled markup while it runs. Every method refuses unless the app allows it (XamlAllowMarkupUpdates).

#include "precomp.h"
#include "XamlDiagnostics.h"
#include "MetadataAPI.h"
#include <RuntimeEnabledFeatures.h>
#include <XamlMarkupUpdate.h>
#include <XamlMarkupUpdateRegistry.h>
#include <roerrorapi.h>

namespace
{
    using ListenerList = XamlMarkupUpdate::CookieList<wrl::ComPtr<IXamlComponentLoadedCallback>>;

    // Intentionally leaked: tool callbacks must not be released during process shutdown.
    ListenerList& Listeners()
    {
        static auto* listeners = new ListenerList();
        return *listeners;
    }

    HRESULT Refuse(HRESULT hr, _In_z_ const WCHAR* message)
    {
        RoOriginateErrorW(hr, 0, message);
        return hr;
    }

    HRESULT EnsureAllowed()
    {
        return XamlMarkupUpdate::IsAllowed()
            ? S_OK
            : Refuse(E_XAMLMARKUPUPDATE_NOTENABLED,
                L"Markup updates are not enabled for this app. Set the EnableXamlMarkupUpdates project property to "
                L"true and build the app again. The app's generated App code then calls XamlAllowMarkupUpdates.");
    }
}

bool XamlMarkupUpdate::IsAllowed()
{
    return RuntimeFeatureBehavior::GetRuntimeEnabledFeatureDetector()->IsFeatureEnabled(
               RuntimeFeatureBehavior::RuntimeEnabledFeature::XamlDiagnostics) &&
           IsEnabledForApp();
}

void XamlMarkupUpdate::InvokeLoadCallbacks(_In_ IInspectable* component, _In_z_ const wchar_t* uri)
{
    if (!Listeners().HasItems())
    {
        return;
    }

    for (const auto& listener : Listeners().Snapshot())
    {
        IGNOREHR(listener->OnComponentLoaded(component, uri));
    }
}

IFACEMETHODIMP XamlDiagnostics::SetComponentXbf(
    _In_z_ LPCWSTR uri,
    UINT32 size,
    _In_reads_(size) const BYTE* xbf)
{
    IFC_RETURN(EnsureAllowed());
    if (uri == nullptr || xbf == nullptr || size == 0)
    {
        return E_INVALIDARG;
    }

    const WCHAR* reason = nullptr;
    const HRESULT hr = XamlMarkupUpdate::SetComponentXbf(uri, xbf, size, &reason);
    return FAILED(hr) && reason ? Refuse(hr, reason) : hr;
}

IFACEMETHODIMP XamlDiagnostics::AdviseComponentLoaded(
    _In_ IXamlComponentLoadedCallback* callback,
    _Out_ DWORD* cookie)
{
    if (cookie == nullptr)
    {
        return E_POINTER;
    }
    *cookie = 0;
    IFC_RETURN(EnsureAllowed());
    if (callback == nullptr)
    {
        return E_INVALIDARG;
    }

    *cookie = Listeners().Add(wrl::ComPtr<IXamlComponentLoadedCallback>(callback));
    return S_OK;
}

IFACEMETHODIMP XamlDiagnostics::UnadviseComponentLoaded(DWORD cookie)
{
    IFC_RETURN(EnsureAllowed());
    if (!Listeners().Remove(cookie))
    {
        return E_INVALIDARG;
    }
    return S_OK;
}

IFACEMETHODIMP XamlDiagnostics::InvalidateTypeCaches()
{
    IFC_RETURN(EnsureAllowed());
    DirectUI::MetadataAPI::InvalidateCustomTypeCaches();
    XamlMarkupUpdate::g_typeCacheGeneration.fetch_add(1);
    return S_OK;
}
