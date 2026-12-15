// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

#include "pch.h"

#include "MarkupUpdateTests.h"
#include <CustomUserControl.h>
#include "CustomTypes.XamlTypeInfo.g.h"
#include <XamlTailored.h>
#include <CustomMetadataRegistrar.h>
#include <appmodel.h>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Tests::Common;
using namespace test_infra;

namespace shared_types = ::Tests::Tools::Shared;

namespace Microsoft { namespace UI { namespace Xaml { namespace Tests { namespace Tools {
    namespace XamlDiagnostics {

        namespace
        {
            const wchar_t c_pageUri[] = L"ms-appx:///resources/native/tools/MarkupUpdatePage.xaml";

            // The app root, as the runtime finds it: the package folder, or the folder of the executable for a
            // process without a package.
            std::filesystem::path AppRoot()
            {
                UINT32 length = 0;
                if (GetCurrentPackagePath(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER)
                {
                    std::wstring path(length, L'\0');
                    VERIFY_ARE_EQUAL(static_cast<LONG>(ERROR_SUCCESS), GetCurrentPackagePath(&length, path.data()));
                    path.resize(wcslen(path.c_str()));
                    return path;
                }
                wchar_t path[MAX_PATH] = {};
                VERIFY_IS_TRUE(GetModuleFileNameW(nullptr, path, ARRAYSIZE(path)) > 0);
                return std::filesystem::path(path).remove_filename();
            }

            // The folder that ms-appx:/// names. Without a package, the test payload uses its Test folder (see
            // ResourcesPriHelper.cpp).
            std::filesystem::path MsAppxRoot()
            {
                UINT32 length = 0;
                const bool packaged = GetCurrentPackagePath(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER;
                return packaged ? AppRoot() : AppRoot() / L"Test";
            }

            std::filesystem::path PermissionFile()
            {
                return AppRoot() / L"Microsoft.UI.Xaml.MarkupUpdates.enabled";
            }

            void AllowMarkupUpdates()
            {
                LOG_OUTPUT(L"App root: %s", AppRoot().c_str());
                std::ofstream(PermissionFile()) << "Test";
                VERIFY_IS_TRUE(std::filesystem::exists(PermissionFile()));
            }

            // The .xbf that the build made from MarkupUpdatePageNew.xaml.
            std::vector<BYTE> ReadNewPageXbf()
            {
                const auto path = MsAppxRoot() / L"resources" / L"native" / L"tools" / L"MarkupUpdatePageNew.xbf";
                std::ifstream file(path, std::ios::binary);
                VERIFY_IS_TRUE(file.good(), path.c_str());
                return std::vector<BYTE>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            }

            IUnknown* Identity(_In_ IInspectable* object)
            {
                wrl::ComPtr<IUnknown> identity;
                VERIFY_SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&identity)));
                return identity.Get();
            }

            class LoadCallback : public wrl::RuntimeClass<wrl::RuntimeClassFlags<wrl::ClassicCom>, IXamlComponentLoadedCallback>
            {
            public:
                IFACEMETHODIMP OnComponentLoaded(_In_ IInspectable* component, _In_ LPCWSTR uri) override
                {
                    Components.push_back(Identity(component));
                    Uris.push_back(uri);
                    return S_OK;
                }

                std::vector<IUnknown*> Components;   // COM identities, only compared
                std::vector<std::wstring> Uris;
            };

            // Loads the markup at c_pageUri onto page. Returns the error, or S_OK.
            HRESULT LoadPage(Page^ page)
            {
                try
                {
                    Application::LoadComponent(page, ref new ::Windows::Foundation::Uri(ref new Platform::String(c_pageUri)), Primitives::ComponentResourceLocation::Application);
                    return S_OK;
                }
                catch (Platform::Exception^ e)
                {
                    return e->HResult;
                }
            }

            std::wstring TextOf(Page^ page)
            {
                auto text = dynamic_cast<TextBlock^>(page->FindName(L"Value"));
                return text ? std::wstring(text->Text->Data()) : std::wstring(L"<none>");
            }

            std::wstring ResourceOf(Page^ page, const wchar_t* key)
            {
                auto keyString = ref new Platform::String(key);
                if (!page->Resources->HasKey(keyString))
                {
                    return L"<none>";
                }
                auto value = dynamic_cast<Platform::String^>(page->Resources->Lookup(keyString));
                return value ? std::wstring(value->Data()) : std::wstring(L"<not a string>");
            }
        }

        bool MarkupUpdateTests::ClassSetup()
        {
            CommonTestSetupHelper::CommonTestClassSetup();
            return true;
        }

        bool MarkupUpdateTests::TestSetup()
        {
            std::error_code ignored;
            std::filesystem::remove(PermissionFile(), ignored);
            TestServices::WindowHelper->InitializeXaml(ref new MetadataProvider(), ref new CustomMetadataRegistrar<shared_types::CustomUserControl>());
            return EnsureTapLoaded();
        }

        bool MarkupUpdateTests::TestCleanup()
        {
            TestServices::WindowHelper->ShutdownXaml();
            TestServices::WindowHelper->VerifyTestCleanup();
            std::error_code ignored;
            std::filesystem::remove(PermissionFile(), ignored);
            return true;
        }

        void MarkupUpdateTests::NextLoadUsesNewMarkup()
        {
            AllowMarkupUpdates();
            wrl::ComPtr<IXamlMarkupUpdateService> service;
            VERIFY_SUCCEEDED(m_tap->QueryXamlDiagnostics(IID_PPV_ARGS(&service)));

            auto callback = wrl::Make<LoadCallback>();
            DWORD cookie = 0;
            VERIFY_SUCCEEDED(service->AdviseComponentLoaded(callback.Get(), &cookie));
            VERIFY_ARE_NOT_EQUAL(0u, static_cast<unsigned int>(cookie));

            Page^ before = nullptr;
            RunOnUIThread([&]()
            {
                before = ref new Page();
                VERIFY_SUCCEEDED(LoadPage(before));
                VERIFY_ARE_EQUAL(std::wstring(L"first"), TextOf(before));
                VERIFY_ARE_EQUAL(std::wstring(L"first"), ResourceOf(before, L"Version"));
            });

            const auto xbf = ReadNewPageXbf();
            VERIFY_SUCCEEDED(service->SetComponentXbf(c_pageUri, static_cast<UINT32>(xbf.size()), xbf.data()));

            RunOnUIThread([&]()
            {
                auto after = ref new Page();
                VERIFY_SUCCEEDED(LoadPage(after));
                VERIFY_ARE_EQUAL(std::wstring(L"second"), TextOf(after));
                VERIFY_ARE_EQUAL(std::wstring(L"second"), ResourceOf(after, L"Version"));
                VERIFY_ARE_EQUAL(std::wstring(L"<none>"), ResourceOf(after, L"OnlyInFirst"));

                // An instance that was loaded before keeps its content. The tool creates it again.
                VERIFY_ARE_EQUAL(std::wstring(L"first"), TextOf(before));

                VERIFY_ARE_EQUAL(2u, callback->Uris.size());
                VERIFY_ARE_EQUAL(std::wstring(c_pageUri), callback->Uris[1]);
                VERIFY_ARE_EQUAL(Identity(reinterpret_cast<IInspectable*>(after)), callback->Components[1]);
                before = nullptr;
            });

            VERIFY_SUCCEEDED(service->UnadviseComponentLoaded(cookie));
            VERIFY_ARE_EQUAL(E_INVALIDARG, service->UnadviseComponentLoaded(cookie));
            RunOnUIThread([&]()
            {
                VERIFY_SUCCEEDED(LoadPage(ref new Page()));
            });
            VERIFY_ARE_EQUAL(2u, callback->Uris.size());
        }

        void MarkupUpdateTests::FailedLoadKeepsTheComponent()
        {
            AllowMarkupUpdates();
            wrl::ComPtr<IXamlMarkupUpdateService> service;
            VERIFY_SUCCEEDED(m_tap->QueryXamlDiagnostics(IID_PPV_ARGS(&service)));

            Page^ page = nullptr;
            RunOnUIThread([&]()
            {
                page = ref new Page();
                VERIFY_SUCCEEDED(LoadPage(page));
            });

            const BYTE notXbf[] = { 'n', 'o', 't', ' ', 'x', 'b', 'f' };
            VERIFY_SUCCEEDED(service->SetComponentXbf(c_pageUri, ARRAYSIZE(notXbf), notXbf));
            RunOnUIThread([&]()
            {
                VERIFY_FAILED(LoadPage(page));
                VERIFY_ARE_EQUAL(std::wstring(L"first"), TextOf(page));
                VERIFY_ARE_EQUAL(std::wstring(L"first"), ResourceOf(page, L"Version"));
                VERIFY_ARE_EQUAL(std::wstring(L"first"), ResourceOf(page, L"OnlyInFirst"));
            });

            const auto xbf = ReadNewPageXbf();
            VERIFY_SUCCEEDED(service->SetComponentXbf(c_pageUri, static_cast<UINT32>(xbf.size()), xbf.data()));
            RunOnUIThread([&]()
            {
                // What a tool does for a component with code (InitializeComponent again on the same instance).
                VERIFY_SUCCEEDED(LoadPage(page));
                VERIFY_ARE_EQUAL(std::wstring(L"second"), TextOf(page));
                VERIFY_ARE_EQUAL(std::wstring(L"second"), ResourceOf(page, L"Version"));
                VERIFY_ARE_EQUAL(std::wstring(L"<none>"), ResourceOf(page, L"OnlyInFirst"));
                page = nullptr;
            });
        }

        void MarkupUpdateTests::RefusedWithoutPermissionFile()
        {
            wrl::ComPtr<IXamlMarkupUpdateService> service;
            VERIFY_SUCCEEDED(m_tap->QueryXamlDiagnostics(IID_PPV_ARGS(&service)));

            const auto xbf = ReadNewPageXbf();
            VERIFY_ARE_EQUAL(E_XAMLMARKUPUPDATE_NOTENABLED, service->SetComponentXbf(c_pageUri, static_cast<UINT32>(xbf.size()), xbf.data()));
            auto callback = wrl::Make<LoadCallback>();
            DWORD cookie = 1;
            VERIFY_ARE_EQUAL(E_XAMLMARKUPUPDATE_NOTENABLED, service->AdviseComponentLoaded(callback.Get(), &cookie));
            VERIFY_ARE_EQUAL(0u, static_cast<unsigned int>(cookie));
            VERIFY_ARE_EQUAL(E_XAMLMARKUPUPDATE_NOTENABLED, service->UnadviseComponentLoaded(1));
            VERIFY_ARE_EQUAL(E_XAMLMARKUPUPDATE_NOTENABLED, service->InvalidateTypeCaches());

            RunOnUIThread([&]()
            {
                auto page = ref new Page();
                VERIFY_SUCCEEDED(LoadPage(page));
                VERIFY_ARE_EQUAL(std::wstring(L"first"), TextOf(page));
            });
            VERIFY_ARE_EQUAL(0u, callback->Uris.size());
        }
    }
} } } } }
