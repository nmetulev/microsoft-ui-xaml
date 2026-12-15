// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

// Markup updates: the replaced .xbf of each component, which the parser reads in place of the file in the app, and
// whether the app allows markup updates. See XamlMarkupUpdate.h.

#include "precomp.h"
#include <BasePALResource.h>
#include <PalResourceManager.h>
#include <XamlMarkupUpdate.h>
#include <XamlMarkupUpdateRegistry.h>
#include "ResourceMemory.h"

namespace
{
    // Intentionally leaked so lookups during process shutdown never touch a destroyed table.
    XamlMarkupUpdate::XbfTable& Table()
    {
        static auto* table = new XamlMarkupUpdate::XbfTable();
        return *table;
    }

    bool TableHasReplacedXbf(const wchar_t* uri, std::size_t count)
    {
        return uri != nullptr && Table().Contains(std::wstring_view(uri, count));
    }

    // A replaced .xbf. It holds its own reference to the content, so it stays valid after the URI is replaced again.
    class ReplacedXbfResource final : public CBasePALResource
    {
    public:
        ReplacedXbfResource(_In_ IPALUri* uri, XamlMarkupUpdate::XbfContent content)
            : CBasePALResource(uri)
            , m_content(std::move(content))
        {
        }

        _Check_return_ HRESULT Load(_Outptr_ IPALMemory** ppMemory) override
        {
            *ppMemory = make_xref<CResourceMemory>(
                const_cast<XUINT8*>(m_content->data()), static_cast<XUINT32>(m_content->size()), this).detach();
            return S_OK;
        }

        _Check_return_ HRESULT Exists(_Out_ bool* pfExists) override
        {
            *pfExists = true;
            return S_OK;
        }

    private:
        XamlMarkupUpdate::XbfContent m_content;
    };

    // Set by XamlAllowMarkupUpdates, which the app's generated startup code calls when the app is built with
    // EnableXamlMarkupUpdates=true. It is never cleared.
    std::atomic<bool> s_allowedByApp{ false };
}

void XamlMarkupUpdate::AllowForApp()
{
    s_allowedByApp.store(true);
}

bool XamlMarkupUpdate::IsEnabledForApp()
{
    return s_allowedByApp.load();
}

_Check_return_ HRESULT XamlMarkupUpdate::SetComponentXbf(
    _In_z_ const wchar_t* uri,
    _In_reads_(size) const std::uint8_t* content,
    std::uint32_t size,
    _Outptr_result_maybenull_z_ const wchar_t** reason)
{
    *reason = Table().Set(uri ? uri : L"", content, size);
    if (*reason)
    {
        return E_INVALIDARG;
    }
    g_replacedXbfProbe = &TableHasReplacedXbf;
    g_markupGeneration.fetch_add(1);
    return S_OK;
}

_Check_return_ HRESULT XamlMarkupUpdate::TryGetReplacedXbf(_In_ IPALUri* pUri, _Outptr_result_maybenull_ IPALResource** ppResource)
{
    *ppResource = nullptr;
    if (!IsActive() || pUri == nullptr)
    {
        return S_OK;
    }

    xstring_ptr strCanonical;
    IFC_RETURN(pUri->GetCanonical(&strCanonical));
    if (auto content = Table().FindXbf(std::wstring_view(strCanonical.GetBuffer(), strCanonical.GetCount())))
    {
        *ppResource = make_xref<ReplacedXbfResource>(pUri, std::move(content)).detach();
    }
    return S_OK;
}
