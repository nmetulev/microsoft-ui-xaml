// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License. See LICENSE in the project root for license information.

namespace Microsoft.UI.Xaml.Markup.Compiler.CodeGen
{
    // EnableXamlUpdatableCodegen: the code the C# templates add so that a .NET metadata update (Edit and Continue) can
    // change the app after the compiler service compiles a page again. Each piece is empty without it, so other builds
    // generate the same code as before.

    internal partial class CSharpPagePass1
    {
        private bool HasUpdatableBindings => IsUpdatableCodegen && Model.CodeInfo.BindStatus != BindStatus.None;

        // A tool can run InitializeComponent again on a live object (it resets _contentLoaded first). The compiled
        // bindings of the previous run stop, and the new ones start: a live element doesn't raise Loading (a live window,
        // Activated) again.
        public string BeforeLoadComponentForUpdates => !HasUpdatableBindings ? string.Empty :
            "            this.Bindings?.StopTracking();\r\n";

        // A tool gives a component new compiled markup at a new URI: it writes the .xbf to the app folder and sets
        // AppContext data "Microsoft.UI.Xaml.Markup.ComponentUri:<the component's URI>" to the new URI. The next
        // instance loads it. No C# update is needed to change the URI.
        public string ResolveUriForUpdates => !IsUpdatableCodegen ? string.Empty :
            "            if (global::System.AppContext.GetData(\"Microsoft.UI.Xaml.Markup.ComponentUri:\" + resourceLocator.OriginalString) is string updatedResourceLocator)\r\n" +
            "            {\r\n" +
            "                resourceLocator = new global::System.Uri(updatedResourceLocator);\r\n" +
            "            }\r\n";

        // The tool learns which objects loaded markup: AppContext data "Microsoft.UI.Xaml.Markup.ComponentLoaded" can
        // hold an Action<object> that gets each component after it loaded.
        public string ComponentLoadedForUpdates => !IsUpdatableCodegen ? string.Empty :
            "            (global::System.AppContext.GetData(\"Microsoft.UI.Xaml.Markup.ComponentLoaded\") as global::System.Action<object>)?.Invoke(this);\r\n";

        public string AfterLoadComponentForUpdates => !HasUpdatableBindings ? string.Empty :
            "            if (((object)this as " + Globalize(KnownTypes.FrameworkElement) + ")?.IsLoaded == true ||\r\n" +
            "                (((object)this as " + Globalize(KnownTypes.Window) + ")?.Content as " + Globalize(KnownTypes.FrameworkElement) + ")?.IsLoaded == true)\r\n" +
            "            {\r\n" +
            "                this.Bindings?.Update();\r\n" +
            "            }\r\n";
    }

    internal partial class CSharpPagePass2
    {
        // Bindings classes in connection ID order: a class for a new element comes after the existing ones. Roslyn can't
        // tell apart the same-named members of a class inserted before an existing one (InvokeFunctionDelegate: ENC0032).
        public System.Collections.Generic.IEnumerable<BindUniverse> BindingsClassOrder => !IsUpdatableCodegen ? (System.Collections.Generic.IEnumerable<BindUniverse>)Model.CodeInfo.BindUniverses :
            System.Linq.Enumerable.OrderBy(Model.CodeInfo.BindUniverses, u => u.ClassConnectionId);

        // A static field's " = false" gives the class a static constructor, and Roslyn fails to update the static
        // constructor of a class that an earlier update added (an x:Bind's Bindings class).
        public string StaticFalseInitializer => IsUpdatableCodegen ? string.Empty : " = false";

        // Bindings created before an update that added their tracking have none.
        public string UpdatableNullConditional => IsUpdatableCodegen ? "?" : string.Empty;

        // Bindings that InitializeComponent replaced stay subscribed to Loading (Activated); they don't start again.
        public string ReplacedBindingsGuard => !IsUpdatableCodegen ? string.Empty :
            "                if (!object.ReferenceEquals(this.dataRoot?.Bindings, this))\r\n" +
            "                {\r\n" +
            "                    return;\r\n" +
            "                }\r\n";
    }

    internal partial class CSharpTypeInfoPass2
    {
        private bool HasUpdatableProvider =>
            IsUpdatableCodegen && !Model.IsPass1 && Model.GenerateTypeInfo && !ProjectInfo.EnableTypeInfoReflection;

        // After an update, .NET calls the MetadataUpdateHandler's ClearCache; the provider then forgets what it looked up, so a
        // type or member the update added is found.
        public string MetadataUpdateHandlerAttribute => !HasUpdatableProvider ? string.Empty :
            "[assembly: global::System.Reflection.Metadata.MetadataUpdateHandler(typeof(" +
            Globalize(ProjectInfo.XamlTypeInfoNamespace) + ".XamlTypeInfoProvider))]\r\n";

        public string ResetIfUpdatedCall => !HasUpdatableProvider ? string.Empty :
            "            ResetIfUpdated();\r\n";

        // Locks in GetMemberByLongName's order (members, then types). A lookup made while this thread holds the type lock (one
        // type's creation looking up another) leaves the reset to the next call, which would otherwise take them the other way.
        public string MetadataUpdateMembers => !HasUpdatableProvider ? string.Empty :
            "        private static int s_updateCount;\r\n" +
            "        private int _updateCountSeen;\r\n" +
            "\r\n" +
            "        public static void ClearCache(global::System.Type[] updatedTypes)\r\n" +
            "        {\r\n" +
            "            global::System.Threading.Interlocked.Increment(ref s_updateCount);\r\n" +
            "        }\r\n" +
            "\r\n" +
            "        private void ResetIfUpdated()\r\n" +
            "        {\r\n" +
            "            if (_updateCountSeen != s_updateCount && !global::System.Threading.Monitor.IsEntered(_xamlTypeCacheByType))\r\n" +
            "            {\r\n" +
            "                lock (_xamlMembers)\r\n" +
            "                {\r\n" +
            "                    lock (_xamlTypeCacheByType)\r\n" +
            "                    {\r\n" +
            "                        _updateCountSeen = s_updateCount;\r\n" +
            "                        _xamlTypeCacheByName.Clear();\r\n" +
            "                        _xamlTypeCacheByType.Clear();\r\n" +
            "                        _xamlMembers.Clear();\r\n" +
            "                        _typeNameTable = null;\r\n" +
            "                        _typeTable = null;\r\n" +
            // An update can reference a library with its own provider; a provider list that the app filled in isn't rebuilt.
            (ProjectInfo.GenerateProviderCode && SchemaInfo.OtherMetadataProviders.Count > 0 ? "                        _otherProviders = null;\r\n" : string.Empty) +
            "                    }\r\n" +
            "                }\r\n" +
            "            }\r\n" +
            "        }\r\n" +
            "\r\n";
    }
}
