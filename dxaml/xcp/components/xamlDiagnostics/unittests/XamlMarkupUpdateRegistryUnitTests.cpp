// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

#include "precomp.h"
#include "XamlMarkupUpdateRegistryUnitTests.h"
#include <XamlMarkupUpdateRegistry.h>
#include <atomic>
#include <functional>
#include <thread>

using namespace XamlMarkupUpdate;

namespace Windows { namespace UI { namespace Xaml { namespace Tests { namespace XamlDiagnostics {

    namespace
    {
        bool Accepted(const wchar_t* uri, const wchar_t* expectedKey)
        {
            std::wstring key;
            return NormalizeComponentUri(uri, key) == nullptr && key == expectedKey;
        }

        bool Refused(const wchar_t* uri)
        {
            std::wstring key;
            return NormalizeComponentUri(uri, key) != nullptr;
        }

        const std::uint8_t c_xbf[] = { 'X', 'B', 'F', 0 };

    }

    void XamlMarkupUpdateRegistryUnitTests::ComponentUrisAreNormalized()
    {
        VERIFY_IS_TRUE(Accepted(L"ms-appx:///MainPage.xaml", L"ms-appx:///mainpage.xbf"));
        VERIFY_IS_TRUE(Accepted(L"ms-appx:///Views/Home.xbf", L"ms-appx:///views/home.xbf"));
        VERIFY_IS_TRUE(Accepted(L"MS-APPX:///Views/HOME.XAML", L"ms-appx:///views/home.xbf"));
        VERIFY_IS_TRUE(Accepted(L"ms-resource:///Files/BrandKit/Themes/Generic.xaml", L"ms-appx:///brandkit/themes/generic.xbf"));
        VERIFY_IS_TRUE(Accepted(L"ms-appx:///CommunityToolkit.WinUI.Controls/Themes/Generic.xbf", L"ms-appx:///communitytoolkit.winui.controls/themes/generic.xbf"));
        VERIFY_IS_TRUE(Accepted(L"ms-appx:///Microsoft.UI.XamlCustom/Page.xaml", L"ms-appx:///microsoft.ui.xamlcustom/page.xbf"));
    }

    void XamlMarkupUpdateRegistryUnitTests::OnlyTheAppsOwnMarkupCanBeReplaced()
    {
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Microsoft.UI.Xaml/Themes/themeresources.xaml"));
        VERIFY_IS_TRUE(Refused(L"MS-APPX:///microsoft.ui.xaml.controls/Generic.xbf"));
        VERIFY_IS_TRUE(Refused(L"ms-resource:///Files/Microsoft.UI.Xaml/Themes/generic.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appdata:///local/Page.xaml"));
        VERIFY_IS_TRUE(Refused(L"file:///C:/temp/Page.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appx://SomePackage/Page.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Pages/../Secret.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///./Page.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Pages//Page.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Pages\\Page.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Page.xaml?x=1"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Page.xaml#x"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Page%2Examl"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///Assets/Logo.png"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///.xaml"));
        VERIFY_IS_TRUE(Refused(L"ms-appx:///"));
        VERIFY_IS_TRUE(Refused(L""));
    }

    void XamlMarkupUpdateRegistryUnitTests::ReplacedXbfIsServedOnlyForXbfRequests()
    {
        XbfTable table;
        VERIFY_IS_FALSE(table.Contains(L"ms-appx:///MainPage.xaml"));

        VERIFY_IS_NULL(table.Set(L"ms-appx:///MainPage.xaml", c_xbf, sizeof(c_xbf)));
        VERIFY_IS_NOT_NULL(table.FindXbf(L"ms-appx:///MainPage.xbf").get());
        VERIFY_IS_NOT_NULL(table.FindXbf(L"ms-resource:///Files/mainpage.XBF").get());
        VERIFY_IS_NULL(table.FindXbf(L"ms-appx:///MainPage.xaml").get());
        VERIFY_IS_NULL(table.FindXbf(L"ms-appx:///OtherPage.xbf").get());

        VERIFY_IS_TRUE(table.Contains(L"ms-appx:///MainPage.xaml"));
        VERIFY_IS_TRUE(table.Contains(L"ms-appx:///MainPage.xbf"));
        VERIFY_IS_FALSE(table.Contains(L"file:///C:/app/MainPage.xbf"));

        VERIFY_IS_NOT_NULL(table.Set(L"ms-appx:///Microsoft.UI.Xaml/x.xaml", c_xbf, sizeof(c_xbf)));
        VERIFY_IS_NOT_NULL(table.Set(L"ms-appx:///Page.xaml", nullptr, 0));
        VERIFY_IS_FALSE(table.Contains(L"ms-appx:///Page.xaml"));
    }

    void XamlMarkupUpdateRegistryUnitTests::ReplacedXbfIsCopied()
    {
        XbfTable table;
        std::uint8_t content[] = { 'a', 'b' };
        VERIFY_IS_NULL(table.Set(L"ms-appx:///Page.xaml", content, sizeof(content)));
        content[0] = 'z';
        const XbfContent first = table.FindXbf(L"ms-appx:///Page.xbf");
        VERIFY_ARE_EQUAL('a', (*first)[0]);

        VERIFY_IS_NULL(table.Set(L"ms-appx:///Page.xaml", c_xbf, sizeof(c_xbf)));
        VERIFY_ARE_EQUAL(sizeof(content), first->size());
        VERIFY_ARE_EQUAL(sizeof(c_xbf), table.FindXbf(L"ms-appx:///Page.xbf")->size());
    }

    void XamlMarkupUpdateRegistryUnitTests::LoadSubscribersByCookie()
    {
        CookieList<std::function<void(int&)>> list;
        int calls = 0;
        VERIFY_IS_FALSE(list.HasItems());
        const auto first = list.Add([](int& n) { n += 1; });
        const auto second = list.Add([](int& n) { n += 10; });
        VERIFY_IS_TRUE(list.HasItems());
        VERIFY_IS_TRUE(first != 0 && second != 0 && first != second);

        for (const auto& callback : list.Snapshot()) { callback(calls); }
        VERIFY_ARE_EQUAL(11, calls);

        VERIFY_IS_TRUE(list.Remove(first));
        VERIFY_IS_FALSE(list.Remove(first));
        VERIFY_IS_FALSE(list.Remove(12345));

        calls = 0;
        for (const auto& callback : list.Snapshot()) { callback(calls); }
        VERIFY_ARE_EQUAL(10, calls);

        bool removedSelf = false;
        std::uint32_t selfCookie = 0;
        selfCookie = list.Add([&](int&) { removedSelf = list.Remove(selfCookie); });
        for (const auto& callback : list.Snapshot()) { callback(calls); }
        VERIFY_IS_TRUE(removedSelf);
        VERIFY_ARE_EQUAL(1u, list.Snapshot().size());

        const auto third = list.Add([](int&) {});
        VERIFY_IS_TRUE(third > selfCookie);
        list.Remove(second);
        list.Remove(third);
        VERIFY_IS_FALSE(list.HasItems());
    }

    void XamlMarkupUpdateRegistryUnitTests::PermissionFilePath()
    {
        VERIFY_ARE_EQUAL(std::wstring(L"C:\\App\\Microsoft.UI.Xaml.MarkupUpdates.enabled"), XamlMarkupUpdate::PermissionFilePath(L"C:\\App"));
        VERIFY_ARE_EQUAL(std::wstring(L"C:\\App\\Microsoft.UI.Xaml.MarkupUpdates.enabled"), XamlMarkupUpdate::PermissionFilePath(L"C:\\App\\"));
    }

    void XamlMarkupUpdateRegistryUnitTests::SubscriberAddedDuringRemovalIsSeen()
    {
        for (int round = 0; round < 200; ++round)
        {
            CookieList<int> list;
            std::atomic<bool> start{ false };
            std::thread churn([&]()
            {
                while (!start.load()) {}
                for (int i = 0; i < 200; ++i)
                {
                    list.Remove(list.Add(i));
                }
            });
            std::thread subscriber([&]()
            {
                while (!start.load()) {}
                list.Add(-1);
            });
            start = true;
            churn.join();
            subscriber.join();

            VERIFY_ARE_EQUAL(1u, list.Snapshot().size());
            VERIFY_IS_TRUE(list.HasItems());
        }
    }}}}}}
