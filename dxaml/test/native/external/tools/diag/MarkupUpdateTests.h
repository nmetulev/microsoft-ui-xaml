// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT License. See LICENSE in the project root for license information.

#pragma once

#include "XamlDiagnosticsTestBase.h"

namespace Microsoft { namespace UI { namespace Xaml { namespace Tests { namespace Tools {
    namespace XamlDiagnostics {

        // IXamlMarkupUpdateService (XamlOM.WinUI.idl): a diagnostics tool gives the running app new compiled markup.
        // Each test runs in its own process, because the runtime keeps the new markup and the app's permission for
        // the life of the process.
        class MarkupUpdateTests : public BaseTestClass<MarkupUpdateTests>
        {
        public:
            BEGIN_TEST_CLASS(MarkupUpdateTests)
                TEST_CLASS_PROPERTY(L"BinaryUnderTest", L"Microsoft.UI.Xaml.dll")
                TEST_CLASS_PROPERTY(L"ArtifactUnderTest", L"XamlOM.WinUI.idl")
                TEST_CLASS_PROPERTY(L"RunAs", L"UAP")
                TEST_CLASS_PROPERTY(L"Classification", L"Integration")
                TEST_CLASS_PROPERTY(L"IsolationLevel", L"Method")
                TEST_CLASS_PROPERTY(L"Hosting:Mode", L"WPF")
                TEST_CLASS_PROPERTY(L"HelixWorkItemCreation", L"CreateWorkItemPerTestClass")
                TEST_CLASS_PROPERTY(L"TestPass:IncludeOnlyOn", L"Desktop")
            END_TEST_CLASS()

            TEST_CLASS_SETUP(ClassSetup)

            TEST_METHOD_SETUP(TestSetup)
            TEST_METHOD_CLEANUP(TestCleanup)

            BEGIN_TEST_METHOD(NextLoadUsesNewMarkup)
                TEST_METHOD_PROPERTY(L"Description", L"After SetComponentXbf, a new instance of the component shows the new markup, an instance loaded before keeps its content, and the load callback reports the load.")
            END_TEST_METHOD()

            BEGIN_TEST_METHOD(FailedLoadKeepsTheComponent)
                TEST_METHOD_PROPERTY(L"Description", L"Markup that does not load leaves the component and its Resources as they were. Valid markup then loads onto the same instance, and its Resources contain only the new keys.")
            END_TEST_METHOD()

            BEGIN_TEST_METHOD(RefusedUntilTheAppAllows)
                TEST_METHOD_PROPERTY(L"Description", L"Until the app calls XamlAllowMarkupUpdates, every method returns E_XAMLMARKUPUPDATE_NOTENABLED and the component keeps its markup. After the call, SetComponentXbf succeeds.")
            END_TEST_METHOD()
        };
    }
} } } } }
