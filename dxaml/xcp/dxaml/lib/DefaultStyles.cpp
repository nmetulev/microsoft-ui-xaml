// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

#include "precomp.h"

#include "DefaultStyles.h"
#include "XamlReader.g.h"
#include "Style.g.h"
#include "Control.g.h"
#include "DXamlCore.h"
#include <ParserAPI.h>
#include <CColor.h>
#include <FrameworkTheming.h>
#include "CValueUtil.h"
#include <xstrutil.h>
#include <TypeNameHelper.h>
#include "xcperrorresource.h"
#include <wininet.h>
#include <OptionalChangeState.h>

using namespace DirectUI;
using namespace xaml_hosting;

namespace
{
    // XamlReplaceDefaultStyles: the replaced themes/generic.xaml files (normalized URI to new URI), for all UI threads.
    // Each StyleCache remembers the generation that it checked and forgets what changed on its next lookup.
    struct DefaultStyleReplacements
    {
        std::mutex Lock;
        std::map<std::wstring, std::wstring> NewUris;
        std::atomic<std::uint32_t> Generation{ 0 };
    };

    // Intentionally leaked, so that lookups during process shutdown never use a destroyed map.
    DefaultStyleReplacements& Replacements()
    {
        static auto* replacements = new DefaultStyleReplacements();
        return *replacements;
    }

    // ms-resource:///Files/Lib/themes/generic.xaml (the URI that WinUI makes) and ms-appx:///Lib/Themes/Generic.xaml (the
    // URI that a tool knows) name the same file.
    std::wstring NormalizeStylesUri(_In_reads_(count) const WCHAR* uri, size_t count)
    {
        std::wstring normalized(uri, count);
        std::transform(normalized.begin(), normalized.end(), normalized.begin(), towlower);
        constexpr std::wstring_view files = L"ms-resource:///files/";
        if (normalized.compare(0, files.size(), files) == 0)
        {
            normalized = L"ms-appx:///" + normalized.substr(files.size());
        }
        return normalized;
    }

    // The new URI for the default styles at uri, or empty.
    std::wstring GetReplacementUri(const std::wstring& uri)
    {
        auto& replacements = Replacements();
        std::lock_guard<std::mutex> lock(replacements.Lock);
        const auto it = replacements.NewUris.find(uri);
        return it == replacements.NewUris.end() ? std::wstring() : it->second;
    }

    void CollectControls(_In_ CUIElement* element, _Inout_ std::vector<xref_ptr<CControl>>& controls)
    {
        if (auto control = do_pointer_cast<CControl>(element))
        {
            controls.emplace_back(control);
        }

        auto children = element->GetUnsortedChildren();
        for (UINT32 i = 0; i < children.GetCount(); i++)
        {
            CollectControls(children[i], controls);
        }
    }
}

#if DBG
static const WCHAR XAML_DEBUG_KEY_NAME[] = XAML_ROOT_KEY L"\\Debug";
static const WCHAR XAML_DEBUG_VALUE_NAME[] = L"GenericXamlPath";

namespace
{
    //---------------------------------------------------------------------------
    //
    //  Synopsis:
    //      Determines whether we should use generic XBF or XAML files for
    //      default styles.
    //
    //  Notes:
    //      Queries the String value "GenericXamlPath" in the registry key
    //      HKLM\[XAML_ROOT_KEY]\Debug. If it doesn't exist, returns TRUE.
    //      If it does exist, its value should be the fully qualified path to generic.xaml.
    //
    //      This was added to help the controls team speed their development process,
    //      since they update generic.xaml frequently.
    //
    //---------------------------------------------------------------------------
    bool ShouldUseGenericXbf()
    {
        WCHAR szXamlGenericXamlPath[MAX_PATH];
        DWORD cbData = sizeof(szXamlGenericXamlPath);

        return ::RegGetValue(HKEY_LOCAL_MACHINE, XAML_DEBUG_KEY_NAME, XAML_DEBUG_VALUE_NAME, RRF_RT_REG_SZ, NULL, szXamlGenericXamlPath, &cbData) != ERROR_SUCCESS;
    }
}
#endif

StyleResourceHelper::StyleResourceHelper()
{
}

StyleResourceHelper::~StyleResourceHelper()
{
}

_Check_return_ HRESULT StyleResourceHelper::GetResourceUriPath(
    _In_opt_z_ const WCHAR* wszLibraryName,
    _In_z_ const WCHAR* wszResourceFileName,
    _Out_ xstring_ptr* pstrResourceUri
    )
{
    HRESULT hr = S_OK;

    XStringBuilder resourceUriBuilder;

    pstrResourceUri->Reset();

    IFC(resourceUriBuilder.Initialize(INTERNET_MAX_URL_LENGTH));

    IFC(resourceUriBuilder.Append(STR_LEN_PAIR(L"ms-resource:///Files/")));

    if (wszLibraryName)
    {
        IFC(resourceUriBuilder.Append(wszLibraryName, xstrlen(wszLibraryName)));
        IFC(resourceUriBuilder.AppendChar(L'/'));
    }

    IFC(resourceUriBuilder.Append(wszResourceFileName, xstrlen(wszResourceFileName)));

    IFC(resourceUriBuilder.DetachString(pstrResourceUri));

Cleanup:
    RRETURN(hr);
}

StyleCache::StyleCache() :
    m_pFrameworkStyles(NULL),
    m_fLoadedAppStyles(FALSE),
    m_fLoadedThemeXaml(FALSE),
    m_fLoadGenericXaml(FALSE),
    m_pAppStyles(NULL)
{
}

StyleCache::~StyleCache()
{
    Clear();
}

_Check_return_ HRESULT StyleCache::LoadStylesFromResourceUri(
    _In_ const xstring_ptr& strResourceUri,
    _Outptr_ ResourceDictionary** ppStyles,
    _Out_ bool *pfResourceLocated)
{
    xref_ptr<IPALMemory> spXamlMemory;
    bool bIsBinaryXaml = false;

    *pfResourceLocated = FALSE;

    // A tool can give this file a new URI (XamlReplaceDefaultStyles). Relative URIs in it resolve against the new URI.
    const std::wstring normalizedUri = NormalizeStylesUri(strResourceUri.GetBuffer(), strResourceUri.GetCount());
    const std::wstring replacementUri = GetReplacementUri(normalizedUri);
    xstring_ptr strLoadUri = strResourceUri;
    if (!replacementUri.empty())
    {
        IFC_RETURN(xstring_ptr::CloneBuffer(replacementUri.c_str(), static_cast<XUINT32>(replacementUri.size()), &strLoadUri));
    }

    if (FAILED(CoreImports::CoreServices_TryGetApplicationResource(DXamlCore::GetCurrent()->GetHandle(), strLoadUri, spXamlMemory.ReleaseAndGetAddressOf(), &bIsBinaryXaml)))
    {
        return S_OK;
    }

    *pfResourceLocated = TRUE;

    Parser::XamlBuffer buffer;
    if (!bIsBinaryXaml)
    {
        buffer.m_bufferType = Parser::XamlBufferType::Text;
        buffer.m_count = spXamlMemory->GetSize();
        buffer.m_buffer = static_cast<const XUINT8*>(spXamlMemory->GetAddress());
    }
    else
    {
        // create dummy data
        buffer.m_bufferType = Parser::XamlBufferType::Text;
        buffer.m_buffer = reinterpret_cast<const XUINT8*>(L" ");
        buffer.m_count = 2;
    }

    IFC_RETURN(LoadStylesFromBuffer(buffer, XSTRING_PTR_EPHEMERAL(L"Microsoft.UI.Xaml.dll"), strLoadUri, ppStyles));
    m_loadedGenericXaml.push_back({ normalizedUri, replacementUri, *ppStyles });

    return S_OK;
}

_Check_return_ HRESULT StyleCache::LoadStylesFromFile(
    _In_z_ const WCHAR* wszXamlFilePath,
    _Outptr_ ResourceDictionary** ppStyles)
{
    HRESULT hr = S_OK;
    ctl::ComPtr<IInspectable> spObject;
    ctl::ComPtr<xaml::IResourceDictionary> spResourceDictionary;

    IFC(StyleCache::LoadFromFile(wszXamlFilePath, &spObject));
    IFC(spObject.As(&spResourceDictionary));

    *ppStyles = static_cast<ResourceDictionary*>(spResourceDictionary.Detach());

Cleanup:
    RRETURN(hr);
}

_Check_return_ HRESULT StyleCache::LoadFromFile(
    _In_z_ const WCHAR* wszXamlFilePath,
    _Outptr_ IInspectable** ppObject)
{
    DWORD dwRead = 0;
    wrl_wrappers::HString strXaml;
    ctl::ComPtr<XamlReaderFactory> spXamlReader;

    HANDLE hFile = CreateFile(
        wszXamlFilePath,
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    auto guard = wil::scope_exit([&hFile]()
    {
        if (hFile)
        {
            CloseHandle(hFile);
        }
    });

    if (INVALID_HANDLE_VALUE == hFile)
    {
        IFC_RETURN(HRESULT_FROM_WIN32(GetLastError()));
    }

    DWORD dwSize = GetFileSize(hFile, nullptr);
    std::unique_ptr<char[]> pBuffer(new char[dwSize]);

    if (!ReadFile(
        hFile,
        pBuffer.get(),
        dwSize,
        &dwRead,
        nullptr))
    {
        IFC_RETURN(HRESULT_FROM_WIN32(GetLastError()));
    }

    IFCEXPECT_RETURN(dwSize == dwRead);

    XUINT32 cchXaml = MultiByteToWideChar(
        CP_UTF8,
        0,
        pBuffer.get(),
        dwSize,
        nullptr,
        0);

    std::unique_ptr<WCHAR[]> wXaml(new WCHAR[cchXaml + 1]);

    if (0 == MultiByteToWideChar(
        CP_UTF8,
        0,
        pBuffer.get(),
        dwSize,
        wXaml.get(),
        cchXaml))
    {
        IFC_RETURN(HRESULT_FROM_WIN32(GetLastError()));
    }

    wXaml[cchXaml] = static_cast<WCHAR>(0);

    IFC_RETURN(strXaml.Set(wXaml.get(), cchXaml));

    IFC_RETURN(ctl::make<XamlReaderFactory>(&spXamlReader));
    IFC_RETURN(spXamlReader->Load(strXaml.Get(), ppObject));


    return S_OK;
}

_Check_return_ HRESULT StyleCache::LoadStylesFromBuffer(
    _In_ const Parser::XamlBuffer& buffer,
    _In_ const xstring_ptr_view& strSourceAssemblyName,
    _In_ const xstring_ptr_view& strResourceUri,
    _Outptr_ ResourceDictionary** ppStyles)
{
    CValue value;

    *ppStyles = nullptr;

    IFC_RETURN(CoreImports::CreateFromXamlBytes(
            DXamlCore::GetCurrent()->GetHandle(),
            buffer,
            strSourceAssemblyName,
            true,
            false,
            strResourceUri,
            &value));

    ctl::ComPtr<IInspectable> spResourceDictionaryAsInsp;
    ctl::ComPtr<xaml::IResourceDictionary> spResourceDictionary;

    IFC_RETURN(CValueBoxer::UnboxObjectValue(&value, nullptr, &spResourceDictionaryAsInsp));

    ctl::ComPtr<xaml::IDependencyObject> pDO;
    pDO.Attach(ctl::query_interface<xaml::IDependencyObject>(spResourceDictionaryAsInsp.Get()));

    // Release reference held by the parser now that UnboxedObject holds a new reference.
    if (pDO)
    {
        static_cast<DependencyObject *>(pDO.Get())->UnpegNoRef();
    }

    IFC_RETURN(spResourceDictionaryAsInsp.As(&spResourceDictionary));

    *ppStyles = static_cast<ResourceDictionary*>(spResourceDictionary.Detach());

    return S_OK;
}

_Check_return_
HRESULT StyleCache::LoadStylesFromResource(
    _In_ const xstring_ptr_view& strResourceName,
    _In_ const xstring_ptr_view& strResourceUri,
    _Outptr_ ResourceDictionary **ppStyles)
{
    Parser::XamlBuffer buffer;

    IFC_RETURN(DXamlCore::GetCurrent()->GetResourceBytes(strResourceName.GetBuffer(), &buffer));
    IFCEXPECT_RETURN(buffer.m_buffer);

    IFC_RETURN(LoadStylesFromBuffer(
        buffer,
        XSTRING_PTR_EPHEMERAL(L"Microsoft.UI.Xaml.dll"), //TODO: do we care about the URIs hardcoding Microsoft.UI.Xaml.dll?
        strResourceUri,
        ppStyles));

    return S_OK;
}

_Check_return_ HRESULT StyleCache::GetFrameworkStyles(_Outptr_ ResourceDictionary** ppStyles)
{
    HRESULT hr = S_OK;

    if (!m_pFrameworkStyles)
    {
        DXamlCore* pCore = DXamlCore::GetCurrent();

        // Check the generic Xaml file path that is set by MUX and load the generic Xaml file from the specified path if it is available.

        bool isGenericXamlFilePathAvailable = IsGenericXamlFilePathAvailableFromMUX();

        if (pCore && isGenericXamlFilePathAvailable)
        {
            m_fLoadGenericXaml = TRUE;

            if (SUCCEEDED(LoadStylesFromFile(pCore->GetGenericXamlFilePath(), &m_pFrameworkStyles)))
            {
                *ppStyles = m_pFrameworkStyles.Get();
                ctl::addref_interface(*ppStyles);

                // Set the ThemeResources with the FrameworkStyles since Generic.Xaml is loaded for Styles and ThemeResources.
                pCore->GetHandle()->SetThemeResources(static_cast<CResourceDictionary*>(m_pFrameworkStyles->GetHandle()));
                m_fLoadedThemeXaml = TRUE;

                goto Cleanup;
            }
            else
            {
                pCore->ClearGenericXamlFilePathFromMUX();

                m_fLoadGenericXaml = FALSE;
            }
        }

#if DBG
        WCHAR szXamlGenericXamlPath[MAX_PATH];
        DWORD cbData = sizeof(szXamlGenericXamlPath);

        if (::RegGetValue(HKEY_LOCAL_MACHINE, XAML_DEBUG_KEY_NAME, XAML_DEBUG_VALUE_NAME, RRF_RT_REG_SZ, NULL, szXamlGenericXamlPath, &cbData) == ERROR_SUCCESS)
        {
            m_fLoadGenericXaml = TRUE;
            if (SUCCEEDED(LoadStylesFromFile(szXamlGenericXamlPath, &m_pFrameworkStyles)))
            {
                *ppStyles = m_pFrameworkStyles.Get();
                ctl::addref_interface(*ppStyles);

                // Set the ThemeResources with the FrameworkStyles since Generic.Xaml is loaded for Styles and ThemeResources.
                pCore->GetHandle()->SetThemeResources(static_cast<CResourceDictionary*>(m_pFrameworkStyles->GetHandle()));
                m_fLoadedThemeXaml = TRUE;

                goto Cleanup;
            }
            else
            {
                m_fLoadGenericXaml = FALSE;
            }
        }
#endif
        // In case we should use XBF
        if (!IsGenericXamlFilePathAvailableFromMUX())
        {
            if (OptionalChangeState::AreOptimizedStylesEnabled())
            {
                IFC(LoadStylesFromResource(
                    XSTRING_PTR_EPHEMERAL(L"Styles_perf2026.xbf"),
                    XSTRING_PTR_EPHEMERAL(L"Microsoft.UI.Xaml;component/themes/generic.xaml"),
                    &m_pFrameworkStyles));
            }
            else
            {
                IFC(LoadStylesFromResource(
                    XSTRING_PTR_EPHEMERAL(L"Styles.xbf"),
                    XSTRING_PTR_EPHEMERAL(L"Microsoft.UI.Xaml;component/themes/generic.xaml"),
                    &m_pFrameworkStyles));
            }
        }

        if (!m_pFrameworkStyles)
        {
            ctl::ComPtr<ResourceDictionary> spResourceDictionary;
            IFC(ctl::make(&spResourceDictionary));

            m_pFrameworkStyles = spResourceDictionary;
        }
    }

    *ppStyles = m_pFrameworkStyles.Get();
    ctl::addref_interface(*ppStyles);

Cleanup:
    RRETURN(hr);
}

_Check_return_ HRESULT StyleCache::GetAppStyles(_Outptr_result_maybenull_ ResourceDictionary** ppStyles)
{
    HRESULT hr = S_OK;
    WCHAR* wszGenericXamlFilePath = NULL;
    xstring_ptr strResourceUri;
    bool fResourceLocated = false;

    if (!m_fLoadedAppStyles)
    {
        // look for a generic.xaml that's in the main resource map (i.e. the app's resources)
        IFC(m_resourceHelper.GetResourceUriPath(NULL, L"themes/generic.xaml", &strResourceUri));

        IFC(LoadStylesFromResourceUri(strResourceUri, &m_pAppStyles, &fResourceLocated));
        if (!fResourceLocated)
        {
            m_fLoadedAppStyles = TRUE;
        }
    }

    *ppStyles = m_pAppStyles;
    ctl::addref_interface(*ppStyles);

Cleanup:
    delete[] wszGenericXamlFilePath;

    RRETURN(hr);
}

_Check_return_ HRESULT StyleCache::LoadThemeResources()
{
    if (m_fLoadedThemeXaml)
    {
        return S_OK;
    }

    if (m_fLoadGenericXaml)
    {
        return S_OK;
    }

    // Prevent recursive calls by setting to TRUE before resources are loaded,
    // because StaticResources in themes could cause another request for
    // ThemeResources to be loaded.
    m_fLoadedThemeXaml = TRUE;
    auto guardLoaded = wil::scope_exit([this] {
        m_fLoadedThemeXaml = FALSE;
    });

    TRACE(TraceAlways, L"Loading theme resources");

    bool useXbf = !IsGenericXamlFilePathAvailableFromMUX();

#if DBG
    useXbf = useXbf ? !!ShouldUseGenericXbf() : false;
#endif
    DXamlCore::GetCurrent()->GetHandle()->SetIsLoadingGlobalThemeResources(true);
    auto guardIsLoading = wil::scope_exit([] {
        DXamlCore::GetCurrent()->GetHandle()->SetIsLoadingGlobalThemeResources(false);
    });

    if (useXbf)
    {
        ctl::ComPtr<ResourceDictionary> themeResources;
        if (OptionalChangeState::AreOptimizedStylesEnabled())
        {
            IFC_RETURN(LoadStylesFromResource(
                XSTRING_PTR_EPHEMERAL(L"ThemeResources_perf2026.xbf"),
                XSTRING_PTR_EPHEMERAL(L"Microsoft.UI.Xaml;component/themes/themeresources.xbf"),
                themeResources.ReleaseAndGetAddressOf()));
            TRACE(TraceAlways, L"Loaded theme resources from ThemeResources_perf2026.xbf");
        }
        else
        {
            IFC_RETURN(LoadStylesFromResource(
                XSTRING_PTR_EPHEMERAL(L"themeresources.xbf"),
                XSTRING_PTR_EPHEMERAL(L"Microsoft.UI.Xaml;component/themes/themeresources.xbf"),
                themeResources.ReleaseAndGetAddressOf()));
            TRACE(TraceAlways, L"Loaded theme resources from themeresources.xbf");
        }
        DXamlCore::GetCurrent()->GetHandle()->SetThemeResources(static_cast<CResourceDictionary*>(themeResources->GetHandle()));
    }
    else
    {
        ctl::ComPtr<ResourceDictionary> styles;
        IFC_RETURN(GetFrameworkStyles(&styles));
        DXamlCore::GetCurrent()->GetHandle()->SetThemeResources(static_cast<CResourceDictionary*>(styles->GetHandle()));
        TRACE(TraceAlways, L"Loaded theme resources from loose file generic.xaml because GenericXamlPath reg key was set.");
    }

    guardLoaded.release();

    return S_OK;
}

void StyleCache::Clear()
{
    if (m_pFrameworkStyles)
    {
        m_pFrameworkStyles->UnpegNoRef();
        m_pFrameworkStyles.Reset();
    }
    ctl::release_interface(m_pAppStyles);
    m_fLoadedAppStyles = FALSE;
    m_stylesMap.clear();
    m_loadedGenericXaml.clear();

    DXamlCore *pCore = DXamlCore::GetCurrent();
    if (pCore != NULL)
    {
        CCoreServices *pCoreServices = pCore->GetHandle();
        if (pCoreServices != NULL)
        {
            pCoreServices->SetThemeResources(nullptr);
        }
    }

    m_fLoadedThemeXaml = FALSE;
    m_fLoadGenericXaml = FALSE;
}

/* static */ std::wstring StyleCache::ReplaceDefaultStyles(_In_z_ const WCHAR* uri, _In_opt_z_ const WCHAR* newUri)
{
    auto& replacements = Replacements();
    const std::wstring key = NormalizeStylesUri(uri, wcslen(uri));
    std::wstring previous;
    {
        std::lock_guard<std::mutex> lock(replacements.Lock);
        const auto it = replacements.NewUris.find(key);
        if (it != replacements.NewUris.end())
        {
            previous = std::move(it->second);
            replacements.NewUris.erase(it);
        }
        if (newUri && *newUri)
        {
            replacements.NewUris[key] = newUri;
        }
    }
    replacements.Generation.fetch_add(1);
    return previous;
}

void StyleCache::ForgetReplacedStyles()
{
    const std::uint32_t generation = Replacements().Generation.load();
    if (generation == m_replacementGeneration)
    {
        return;
    }
    m_replacementGeneration = generation;

    for (auto loaded = m_loadedGenericXaml.begin(); loaded != m_loadedGenericXaml.end();)
    {
        if (GetReplacementUri(loaded->Uri) == loaded->LoadedFrom)
        {
            ++loaded;
            continue;
        }

        // Every library and namespace that uses these styles (directly, from a parent namespace, or as the app's
        // fallback) loads them again.
        const ResourceDictionary* stale = loaded->StylesNoRef;
        for (auto entry = m_stylesMap.begin(); entry != m_stylesMap.end();)
        {
            entry = entry->second.Holds(stale) ? m_stylesMap.erase(entry) : std::next(entry);
        }
        if (m_pAppStyles == stale)
        {
            ctl::release_interface(m_pAppStyles);
            m_fLoadedAppStyles = FALSE;
        }
        loaded = m_loadedGenericXaml.erase(loaded);
    }
}

_Check_return_ HRESULT StyleCache::GetStyles(
    _In_z_ const WCHAR* wszNamespace,
    _In_opt_z_ const WCHAR* wszAssemblyName,
    _In_opt_ wf::IUriRuntimeClass* pUri,
    _Outptr_result_maybenull_ ResourceDictionary** ppStyles)
{
    HRESULT hr = S_OK;
    bool fFound = false;
    bool fAddToCache = true;
    ResourceDictionary* pStyles = NULL;
    bool fFrameworkNamespace;
    WCHAR* wszGenericXamlFilePath = NULL;
    WCHAR* wszParentNamespace = NULL;
    bool fResourceLocated = false;

    // the library name is the assembly name if available, else the namespace
    const WCHAR* wszLibraryName = wszAssemblyName ? wszAssemblyName : wszNamespace;
    xstring_ptr strStyleCacheKey;

    // create the cache key for this control's style
    if (!pUri)
    {
        // if DefaultStyleResourceUri is not defined, use the assembly name or namespace as the cache key
        IFC(xstring_ptr::CloneBuffer(wszLibraryName, xstrlen(wszLibraryName), &strStyleCacheKey));
    }
    else
    {
        // if DefaultStyleResourceUri is defined, use the full URI string as the cache key
        wrl_wrappers::HString strResourceUri;
        IFC(pUri->get_AbsoluteUri(strResourceUri.GetAddressOf()));
        IFC(xstring_ptr::CloneRuntimeStringHandle(strResourceUri.Get(), &strStyleCacheKey));
    }

    *ppStyles = NULL;

    ForgetReplacedStyles();

    // Styles can reference theme resources, so make sure it's loaded
    if (!m_fLoadedThemeXaml)
    {
        IFC(LoadThemeResources());
    }

    // fast path: check cache
    {
        NamespaceEntry namespaceEntry;
        auto itStylesMap = m_stylesMap.find(strStyleCacheKey);

        if (itStylesMap != m_stylesMap.end())
        {
            namespaceEntry = itStylesMap->second;
            fFound = TRUE;
            fAddToCache = FALSE; // already in cache
            namespaceEntry.GetStyles(&pStyles);
        }
    }

    // check for DefaultStyleKeyUri: if available, use the full URI to find the style
    if (pUri && !fFound)
    {
        IFC(LoadStylesFromResourceUri(strStyleCacheKey, &pStyles, &fFound));

        // report error and exit the application if DefaultStyleKeyUri is set and invalid
        if (!fFound)
        {
            IFC(AgError(AG_E_RUNTIME_STYLE_DEFAULTSTYLERESOURCEURI_NOT_FOUND));
        }
    }

    // check for a framework type
    if (!fFound)
    {
        IFC(TypeNameHelper::IsFrameworkNamespace(wszNamespace, &fFrameworkNamespace));
        if (fFrameworkNamespace)
        {
            fFound = TRUE;
            IFC(GetFrameworkStyles(&pStyles));
        }
    }

    // look for generic.xaml in the resource map associated with the assembly name or namespace
    if (!fFound)
    {
        xstring_ptr strResourceUri;

        IFC(m_resourceHelper.GetResourceUriPath(
            wszLibraryName,
            L"themes/generic.xaml",
            &strResourceUri));

        IFC(LoadStylesFromResourceUri(strResourceUri, &pStyles, &fResourceLocated));
        if (fResourceLocated)
        {
            fFound = TRUE;
        }
    }

    // check parent namespace - unless an assembly name was available
    if (!fFound && !wszAssemblyName)
    {
        IFC(TypeNameHelper::GetNamespace(wszNamespace, &wszParentNamespace));
        if (wszParentNamespace)
        {
            fFound = TRUE;
            IFC(GetStyles(wszParentNamespace, nullptr, nullptr, &pStyles));
        }
    }

    // last resort: fall back to app styles
    if (!fFound)
    {
        fFound = TRUE;
        IFC(GetAppStyles(&pStyles));
    }

    if (fAddToCache)
    {
        VERIFY_COND(m_stylesMap.insert({ strStyleCacheKey, NamespaceEntry(pStyles) }), .second);
    }

    // return to caller
    *ppStyles = pStyles;
    pStyles = NULL;

Cleanup:
    ctl::release_interface(pStyles);
    delete[] wszGenericXamlFilePath;
    delete[] wszParentNamespace;

    RRETURN(hr);
}

bool StyleCache::IsGenericXamlFilePathAvailableFromMUX() const
{
    return !DXamlCore::GetCurrent()->GetGenericXamlFilePathFromMUX().IsNull();
}

__inline DWORD FormatToARGB(DWORD color)
{
    return (((((GetRValue(color) << 8) + GetGValue(color)) << 8) + GetBValue(color)) | (0xFF000000 & color));
}

_Check_return_ HRESULT
DefaultStyles::RefreshReplacedStyles()
{
    m_cache.ForgetReplacedStyles();

    // Collect first: a new template removes the old template's controls from the tree.
    std::vector<xref_ptr<CControl>> controls;
    for (const auto& contentRoot : DXamlCore::GetCurrent()->GetHandle()->GetContentRootCoordinator()->GetContentRoots())
    {
        if (CUIElement* root = contentRoot->GetVisualTreeNoRef()->GetRootElementNoRef())
        {
            CollectControls(root, controls);
        }
    }

    std::vector<xref_ptr<CControl>> changed;
    for (const auto& control : controls)
    {
        bool styleChanged = false;
        if (control->IsActive())
        {
            IFC_RETURN(control->RefreshBuiltInStyle(&styleChanged));
        }
        if (styleChanged)
        {
            changed.push_back(control);
        }
    }

    // Apply the new templates now, not at the next layout pass, so that an error in a template is returned here. The
    // controls in a new template can use replaced styles too.
    while (!changed.empty())
    {
        const xref_ptr<CControl> control = std::move(changed.back());
        changed.pop_back();
        BOOLEAN addedVisuals = FALSE;
        if (control->IsActive())
        {
            IFC_RETURN(control->InvokeApplyTemplate(&addedVisuals));
        }
        if (addedVisuals)
        {
            if (CUIElement* templateRoot = control->GetFirstChildNoAddRef())
            {
                CollectControls(templateRoot, changed);
            }
        }
    }

    return S_OK;
}

_Check_return_ HRESULT
DefaultStyles::RefreshImmersiveColors()
{
    // Force a theme change to rebuild the color resources.
    IFC_RETURN(DXamlCore::GetCurrent()->GetHandle()->GetFrameworkTheming()->OnThemeChanged(true /*forceUpdate*/));
    return S_OK;
}

_Check_return_ HRESULT DefaultStyles::GetDefaultStyleByTypeInfo(
    _In_ const CClassInfo* pType,
    _Outptr_result_maybenull_ Style** ppStyle)
{
    HRESULT hr = S_OK;
    ResourceDictionary* pStyles = NULL;

    // For now, only allow this function to be called on built-in types. We'll need to refactor
    // things further to enable this fast-path for custom types as well.
    ASSERT(pType->IsBuiltinType());

    IFC(m_cache.GetFrameworkStyles(&pStyles));

    IFC(ResolveStyle(pType, pStyles, ppStyle));

Cleanup:
    ctl::release_interface(pStyles);
    RRETURN(hr);
}

_Check_return_ HRESULT DefaultStyles::GetDefaultStyleByTypeName(
    _In_ const xstring_ptr& strTypeName,
    _In_ const xstring_ptr& strAssemblyName,
    _In_opt_ wf::IUriRuntimeClass* pUri,
    _Outptr_result_maybenull_ Style** ppStyle)
{
    HRESULT hr = S_OK;
    WCHAR* wszNamespace = NULL;
    ResourceDictionary* pStyles = NULL;
    wchar_t* szTraceString = nullptr;

    IFC(TypeNameHelper::GetNamespace(strTypeName.GetBuffer(), &wszNamespace));
    hr = m_cache.GetStyles(wszNamespace, strAssemblyName.GetBuffer(), pUri, &pStyles);

    // If DefaultStyleResourceUri is defined and invalid, trace and fail-fast
    if(AgCodeFromHResult(hr) == AG_E_RUNTIME_STYLE_DEFAULTSTYLERESOURCEURI_NOT_FOUND)
    {
        // Prepare the error parameters
        wrl_wrappers::HString strResourceUri;
        IFC(pUri->get_AbsoluteUri(strResourceUri.GetAddressOf()));
        xstring_ptr strUri;
        IFC(xstring_ptr::CloneRuntimeStringHandle(strResourceUri.Get(), &strUri));

        xephemeral_string_ptr parameters[3];
        strTypeName.Demote(&parameters[0]);
        strAssemblyName.Demote(&parameters[1]);
        strUri.Demote(&parameters[2]);

        // Get the ErrorService
        DXamlCore* pCore = DXamlCore::GetCurrentNoCreate();
        IFCPTR(pCore);
        CCoreServices* pCCoreServices = pCore->GetHandle();
        IErrorService *pErrorService = nullptr;
        IFC(pCCoreServices->getErrorService(&pErrorService));
        IFCPTR(pErrorService);

        // Report error : 'DefaultStyleResourceUri not found'
        IFC(pErrorService->ReportGenericError(E_NER_INVALID_OPERATION, RuntimeError, AG_E_RUNTIME_STYLE_DEFAULTSTYLERESOURCEURI_NOT_FOUND, 1, 0, 0, parameters, 3));

        // Trace error
        IError* pError = nullptr;
        xstring_ptr message;
        IFC(pErrorService->GetLastReportedError(&pError));
        IFC(pError->GetErrorMessage(&message));
        OutputDebugString(message.GetBuffer());

        // CXcpBrowserHost::ApplicationStartupEvent will swallow the failed hresult : fail-fast here
        FAIL_FAST_USING_EXISTING_ERROR_CONTEXT(E_NER_INVALID_OPERATION);
    }

    IFC(hr);

    //
    // If we have a platform metadata provider, and are being asked to resolve
    // a framework type by name, this means we're trying to obtain the style
    // for a platform-specific type. If that's the case, we need to make sure
    // to load the XBF, just as we do for built-in types...
    //
    bool fFrameworkNamespace = false;

    IFC(TypeNameHelper::IsFrameworkNamespace(
        wszNamespace,
        &fFrameworkNamespace));

    IFC(ResolveStyle(strTypeName, pStyles, ppStyle));

Cleanup:
    delete[] wszNamespace;
    delete[] szTraceString;
    ctl::release_interface(pStyles);

    RRETURN(hr);
}

_Check_return_ HRESULT DefaultStyles::ResolveStyle(
    _In_ const CClassInfo* pType,
    _In_opt_ ResourceDictionary* pStyles,
    _Outptr_result_maybenull_ Style** ppStyle)
{
    return ResolveStyle(pType->GetFullName(), pStyles, ppStyle);
}

_Check_return_ HRESULT DefaultStyles::ResolveStyle(
    _In_ const xstring_ptr& strTypeName,
    _In_opt_ ResourceDictionary* pStyles,
    _Outptr_result_maybenull_ Style** ppStyle)
{
    CValue valueFromCore;

    *ppStyle = nullptr;

    if (!pStyles)
    {
        return S_OK;
    }

    IFC_RETURN(pStyles->GetItem(
        strTypeName,
        false,
        true,
        &valueFromCore));

    if (valueFromCore.IsNull())
    {
        return S_OK;
    }

    KnownTypeIndex valueTypeIndex = CValueUtil::GetTypeIndex(valueFromCore);
    IFCEXPECT_RETURN(KnownTypeIndex::Style == valueTypeIndex);

    ctl::ComPtr<DependencyObject> styleAsDO;
    IFC_RETURN(DXamlCore::GetCurrent()->GetPeer(
        valueFromCore.AsObject(),
        valueTypeIndex,
        &styleAsDO));

    *ppStyle = static_cast<Style*>(styleAsDO.Detach());

    return S_OK;
}

//------------------------------------------------------------------------
//
//  Method:   DefaultStyles::ResolveTypeName
//
//  Synopsis: Takes an IInspectable* (a value of the DefaultStyleKey property),
//            and resolves it to a type name.
//
//            The IInspectable can be in several supported forms.
//            For CLR, we support IReference<TypeName>. This corresponds to
//                this.DefaultStyleKey = typeof(MyControl);
//
//            For C++ and ABI, we support IPropertyValue of type string. This
//            corresponds to
//                this.DefaultStyleKey = "MyNamespace.MyControl";
//
//------------------------------------------------------------------------
_Check_return_ HRESULT DefaultStyles::ResolveTypeName(
    _In_ IInspectable* pValue,
    _Out_ xstring_ptr* pstrTypeName,
    _Out_ xstring_ptr* pstrAssemblyName,
    _Outptr_result_maybenull_ const CClassInfo** ppType)
{
    HRESULT hr = S_OK;
    wf::IReference<wxaml_interop::TypeName>* pTypeNameRef = NULL;
    wxaml_interop::TypeName typeName = {};
    wf::IPropertyValue* pPropValue = NULL;
    wrl_wrappers::HString strValue;

    pstrTypeName->Reset();
    pstrAssemblyName->Reset();
    *ppType = NULL;

    // IReference<TypeName>
    if (SUCCEEDED(ctl::do_query_interface(pTypeNameRef, pValue)))
    {
        xstring_ptr strAssemblyQualifiedName;

        IFC(pTypeNameRef->get_Value(&typeName));
        IFC(MetadataAPI::GetClassInfoByTypeName(typeName, ppType));
        IFC(xstring_ptr::CloneRuntimeStringHandle(typeName.Name, &strAssemblyQualifiedName));

        IFC(TypeNameHelper::ParseAssemblyQualifiedTypeName(strAssemblyQualifiedName, pstrTypeName, pstrAssemblyName));

        goto Cleanup;
    }

    // IPropertyValue
    if (SUCCEEDED(ctl::do_query_interface(pPropValue, pValue)))
    {
        wf::PropertyType propType;

        IFC(pPropValue->get_Type(&propType));

        if (wf::PropertyType_String == propType)
        {
            IFC(pPropValue->GetString(strValue.GetAddressOf()));

            IFC(xstring_ptr::CloneRuntimeStringHandle(strValue.Get(), pstrTypeName));
        }
    }

Cleanup:
    ReleaseInterface(pTypeNameRef);
    DELETE_STRING(typeName.Name);
    ReleaseInterface(pPropValue);

    RRETURN(hr);
}

_Check_return_ HRESULT DefaultStyles::GetDefaultStyleByKey(
    _In_ DependencyObject* pDO,
    _Outptr_result_maybenull_ Style** ppStyle)
{

    HRESULT hr = S_OK;
    xaml_controls::IControlProtected* pControl = NULL;
    IInspectable* pValue = NULL;
    xstring_ptr strTypeName;
    xstring_ptr strAssemblyName;
    const CClassInfo* pType = NULL;

    *ppStyle = NULL;

    // The GetDefaultStyleBy* methods below can go through GetFrameworkStyles() to load
    // theme resources. Just return if we're currently loading them so we don't reenter.
    if (DXamlCore::GetCurrent()->GetHandle()->IsLoadingGlobalThemeResources())
    {
        goto Cleanup;
    }

    pControl = ctl::query_interface<xaml_controls::IControlProtected>(pDO);
    if (!pControl)
    {
        goto Cleanup;
    }

    IFC(static_cast<Control*>(pControl)->GetCalculatedDefaultStyleKey(&pType, &pValue));
    if (!pType && !pValue)
    {
        goto Cleanup;
    }

    if (pType)
    {
        ASSERT(pType->IsBuiltinType());

        IFC(GetDefaultStyleByTypeInfo(pType, ppStyle));
    }
    else
    {
        IFC(ResolveTypeName(pValue, &strTypeName, &strAssemblyName, &pType));

        if (pType && pType->IsBuiltinType())
        {
            // Handle the case where a custom type is using a DefaultStyleKey of a known type that it subclasses.
            IFC(GetDefaultStyleByTypeInfo(pType, ppStyle));
        }
        else if (!strTypeName.IsNullOrEmpty())
        {
            // Handle default styles for custom types.
            Microsoft::WRL::ComPtr<wf::IUriRuntimeClass> pUri;
            IFC(static_cast<Control*>(pControl)->get_DefaultStyleResourceUri(pUri.GetAddressOf()));
            IFC(GetDefaultStyleByTypeName(strTypeName, strAssemblyName, pUri.Get(), ppStyle));
        }
    }

Cleanup:
    ReleaseInterface(pControl);
    ReleaseInterface(pValue);

    RRETURN(hr);
}

// Exported from Microsoft.UI.Xaml.dll (PRIVATE, see Microsoft.UI.Xaml.def). A tool replaced a themes/generic.xaml file:
// later loads of the default styles at uri read newUri instead. uri is the file as the app's build has it, for example
// ms-appx:///MyLibrary/Themes/Generic.xaml (a library) or ms-appx:///Themes/Generic.xaml (the app). A null newUri goes
// back to the built file. On a UI thread, the live controls of that thread whose default style changed get the new one
// and apply its template. If that fails (for example, a template has a value that is not valid), they go back to the
// previous styles and the error is returned. Other UI threads use the new styles for controls created later.
extern "C" HRESULT WINAPI XamlReplaceDefaultStyles(_In_z_ LPCWSTR uri, _In_opt_z_ LPCWSTR newUri)
{
    if (uri == nullptr || *uri == L'\0')
    {
        return E_INVALIDARG;
    }

    const std::wstring previousUri = StyleCache::ReplaceDefaultStyles(uri, newUri);

    DXamlCore* core = DXamlCore::GetCurrentNoCreate();
    if (core == nullptr || core->GetDefaultStyles() == nullptr)
    {
        return S_OK;
    }

    const HRESULT hr = core->GetDefaultStyles()->RefreshReplacedStyles();
    if (FAILED(hr))
    {
        Microsoft::WRL::ComPtr<IRestrictedErrorInfo> errorInfo;
        IGNOREHR(::GetRestrictedErrorInfo(&errorInfo));
        StyleCache::ReplaceDefaultStyles(uri, previousUri.empty() ? nullptr : previousUri.c_str());
        IGNOREHR(core->GetDefaultStyles()->RefreshReplacedStyles());
        // The error is returned here, so it must not also be reported later or added to the text of a later error.
        IGNOREHR(ErrorHelper::CleanupCoreErrorState());
        if (errorInfo)
        {
            IGNOREHR(::SetRestrictedErrorInfo(errorInfo.Get()));

            // Return the code that the error info has (for example, a parser error), so that callers use its text.
            AutoBstr description;
            AutoBstr restrictedDescription;
            AutoBstr capabilitySid;
            HRESULT errorInfoHr = S_OK;
            if (SUCCEEDED(errorInfo->GetErrorDetails(description.FreeAndGetAddressOf(), &errorInfoHr,
                    restrictedDescription.FreeAndGetAddressOf(), capabilitySid.FreeAndGetAddressOf()))
                && FAILED(errorInfoHr))
            {
                return errorInfoHr;
            }
        }
        return hr;
    }
    return S_OK;
}
