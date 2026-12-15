// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.VisualStudio.TestTools.UnitTesting;
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using Win8Xaml.CompilerProxies;

namespace UnitTests
{
    // XamlCompiler.exe --serve (XamlCompilerService): a compiler that stays loaded and compiles a project's pages again.
    [TestClass]
    public class XamlCompilerServiceTests
    {
        TestHelper _testHelper;

        [TestInitialize]
        public void SchemaInit()
        {
            _testHelper = new TestHelper();
        }

        [TestMethod]
        public void XamlCompilerService_ImagesWithReorderedTypesResolveTypesByName()
        {
            // The compiler service replaces the project's assembly with each newer build, at the same location; a newer
            // build can give the same types other metadata tokens.
            byte[] first = CompileImage("namespace App { public class Contact { } public class Message { } }");
            byte[] second = CompileImage("namespace App { public class Message { } public class Contact { } }");
            object universe = new ProxyHelper("Microsoft.UI.Xaml.Markup.Compiler.Lmr.XamlTypeUniverse").CreateInstance(new object[] { true });
            MethodInfo load = universe.GetType().GetMethod("LoadAssemblyFromImage");
            MethodInfo unload = universe.GetType().GetMethod("UnloadAssembly");
            string location = Path.Combine(Path.GetTempPath(), "App.dll");

            var firstBuild = (Assembly)load.Invoke(universe, new object[] { first, location });
            var cache = new Dictionary<Type, string> { { firstBuild.GetType("App.Contact"), "Contact" } };
            unload.Invoke(universe, new object[] { firstBuild });
            var secondBuild = (Assembly)load.Invoke(universe, new object[] { second, location });

            // Types of the first build that something still holds can create more of them; they don't stand in for the
            // second build's types, by token or by equality.
            firstBuild.GetTypes();
            Assert.AreEqual("App.Contact", secondBuild.GetType("App.Contact").FullName);
            Assert.AreEqual("App.Message", secondBuild.GetType("App.Message").FullName);
            Assert.IsFalse(cache.ContainsKey(secondBuild.GetType("App.Message")));
        }

        [TestMethod]
        public void XamlCompilerService_ACompileKeepsNoTypesForTheNext()
        {
            // TypeForCodeGen caches per XamlType. A compiler that stays loaded would keep every compile's types, and with
            // them every build of the project's assembly it read.
            DirectUISchemaContext schema = _testHelper.LoadSchema(SchemaMode.ManagedRuntime | SchemaMode.LoadUserDll);
            object xamlType = schema.GetXamlType(schema.TypeResolver.GetTypeByFullName("LibManagedDll.MyDataClass")).Instance;
            Type extensions = new ProxyHelper("Microsoft.UI.Xaml.Markup.Compiler.CodeGen.TypeForCodeGenExtensionMethods").GetMethod("CSharpName", BindingFlags.Public | BindingFlags.Static).DeclaringType;
            extensions.GetMethod("CSharpName").Invoke(null, new[] { xamlType });
            var cache = (System.Collections.IDictionary)extensions.GetField("cache", BindingFlags.NonPublic | BindingFlags.Static).GetValue(null);
            Assert.IsTrue(cache.Count > 0);

            InstanceCacheManager.ClearCache();
            Assert.AreEqual(0, cache.Count);
        }

        [TestMethod]
        public void XamlCompilerService_DesignTimeInputsGetAnError()
        {
            // What a design-time build writes to input.json.
            Type inputsType = new ProxyHelper("Microsoft.UI.Xaml.Markup.Compiler.XamlCompilerService").GetMethod("Compile").DeclaringType
                .GetConstructors().Single().GetParameters()[0].ParameterType;
            object inputs = Activator.CreateInstance(inputsType);
            inputsType.GetProperty("IsPass1").SetValue(inputs, true);
            inputsType.GetProperty("CompileMode").SetValue(inputs, "DesignTimeBuild");

            object service = new ProxyHelper("Microsoft.UI.Xaml.Markup.Compiler.XamlCompilerService").CreateInstance(new object[] { inputs, Path.GetTempPath() });
            object result = service.GetType().GetMethod("Compile").Invoke(service, new object[] { 2, new[] { "MainPage.xaml" }, null });

            Assert.IsFalse((bool)result.GetType().GetProperty("Success").GetValue(result));
            var diagnostics = (System.Collections.IList)result.GetType().GetProperty("Diagnostics").GetValue(result);
            Assert.AreEqual(1, diagnostics.Count);
            StringAssert.Contains((string)diagnostics[0].GetType().GetProperty("Message").GetValue(diagnostics[0]), "design-time build");

            // Accept and Discard have nothing to do.
            service.GetType().GetMethod("Accept").Invoke(service, null);
            service.GetType().GetMethod("Discard").Invoke(service, null);
        }

        private static byte[] CompileImage(string code)
        {
            CSharpCompilation compilation = CSharpCompilation.Create("App", new[] { CSharpSyntaxTree.ParseText(code) },
                new[] { MetadataReference.CreateFromFile(typeof(object).Assembly.Location) },
                new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary));
            using (var stream = new MemoryStream())
            {
                Assert.IsTrue(compilation.Emit(stream).Success);
                return stream.ToArray();
            }
        }
    }
}
