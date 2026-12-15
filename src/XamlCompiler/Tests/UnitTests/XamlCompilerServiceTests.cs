// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.VisualStudio.TestTools.UnitTesting;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Web.Script.Serialization;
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

        [TestMethod]
        public void XamlCompilerService_AnEditedPageMatchesACleanCompile()
        {
            // One service compiles a page, then the page after an edit that adds a named element. Nothing from the first
            // compile may change the second: its files must be what a new service, a clean compile of the edited project,
            // returns for them. (The new service also returns XamlTypeInfo, because it reads every page the first time.)
            using (var project = ServeProject.CopyOf(@"Basic\CSharp\Simple\generated"))
            using (var service = new ServeProcess(project.InputJson))
            {
                service.CompileAndAccept("MainPage.xaml");
                project.Edit("MainPage.xaml", "<Button x:Name=\"Button1\"/>", "<Button x:Name=\"Button1\"/><CalendarDatePicker x:Name=\"AddedByEdit\"/>");
                Dictionary<string, string> edited = service.CompileAndAccept("MainPage.xaml");
                StringAssert.Contains(edited.Single(f => f.Key.EndsWith("MainPage.g.i.cs", StringComparison.OrdinalIgnoreCase)).Value, "AddedByEdit");

                using (var clean = new ServeProcess(project.InputJson))
                {
                    Dictionary<string, string> expected = clean.CompileAndAccept("MainPage.xaml");
                    CollectionAssert.IsSubsetOf(edited.Keys.ToList(), expected.Keys.ToList());
                    foreach (KeyValuePair<string, string> file in edited)
                    {
                        Assert.AreEqual(expected[file.Key], file.Value, file.Key);
                    }
                }
            }
        }

        [TestMethod]
        public void XamlCompilerService_ACompileTheAppNeverGotDoesntHideNewTypes()
        {
            // With EnableXamlUpdatableCodegen, the build records what its XamlTypeInfo has, and the service starts from
            // that. A host's first compile can be one whose output the app never gets (a warm-up), and it can read a page
            // that a save already changed. The save's compile must still return XamlTypeInfo with the page's new types.
            // A new service on the same build continues from what was accepted: the app has them now.
            const string edited = "<Button x:Name=\"Button1\"/><RatingControl x:Name=\"Stars\" Value=\"{x:Bind Stars.Value}\"/>";
            Func<Dictionary<string, string>, string> typeInfo = files =>
                files.Where(f => f.Key.EndsWith("XamlTypeInfo.g.cs", StringComparison.OrdinalIgnoreCase)).Select(f => f.Value).SingleOrDefault();
            using (var project = ServeProject.CopyOf(@"Basic\CSharp\Simple\generated"))
            {
                project.BuildWithUpdatableCodegen();
                project.Edit("MainPage.xaml", "<Button x:Name=\"Button1\"/>", edited);
                using (var service = new ServeProcess(project.InputJson))
                {
                    service.Compile(1, "App.xaml");
                    service.Compile(2, "App.xaml");
                    StringAssert.Contains(typeInfo(service.CompileAndAccept("MainPage.xaml")) ?? "(no XamlTypeInfo)", "Microsoft.UI.Xaml.Controls.RatingControl");
                }
                using (var restarted = new ServeProcess(project.InputJson))
                {
                    Assert.IsNull(typeInfo(restarted.CompileAndAccept("MainPage.xaml")));
                }
            }
        }

        [TestMethod]
        public void XamlCompilerService_AnUpdateRebuildsTheProviderListOfXamlTypeInfo()
        {
            // An update can add a reference to a library with its own provider. After the update, XamlTypeInfo must ask the
            // providers of its new code, so its reset also forgets the list of other providers that it built.
            using (var project = ServeProject.CopyOf(@"Basic\CSharp\Simple\generated"))
            {
                project.BuildWithUpdatableCodegen();
                string typeInfo = File.ReadAllText(Path.Combine(project.Folder, "obj", "XamlTypeInfo.g.cs"));
                int reset = typeInfo.IndexOf("private void ResetIfUpdated()", StringComparison.Ordinal);
                Assert.IsTrue(reset >= 0, typeInfo);
                StringAssert.Contains(typeInfo.Substring(reset, typeInfo.IndexOf("\r\n        }\r\n", reset, StringComparison.Ordinal) - reset), "_otherProviders = null;");
            }
        }
        [TestMethod]
        public void XamlCompilerService_AnAssemblyThatGainsAndLosesAControlManyTimes()
        {
            // The project's assembly changes on every compile, and the service loads the new one and unloads the old one.
            // Here a control comes and goes 40 times, and a page uses it when it is there. Every compile must succeed,
            // XamlTypeInfo must list the control when the service generates it, and the service's memory must not grow
            // with the number of compiles.
            const string control = "namespace Simple { public sealed class ServeTestControl : Microsoft.UI.Xaml.Controls.Control { } }";
            const string page = "<Page x:Class=\"Simple.ServeTestPage\" xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\" " +
                "xmlns:x=\"http://schemas.microsoft.com/winfx/2006/xaml\" xmlns:local=\"using:Simple\"><Grid>{0}</Grid></Page>";
            using (var project = ServeProject.CopyOf(@"Basic\CSharp\Simple\generated"))
            {
                const string pageClass = "namespace Simple { public sealed partial class ServeTestPage : Microsoft.UI.Xaml.Controls.Page { } }";
                byte[] without = project.CompileImage(pageClass);
                byte[] with = project.CompileImage(pageClass, control);
                using (var service = new ServeProcess(project.InputJson))
                {
                    long warm = 0;
                    for (int round = 1; round <= 40; round++)
                    {
                        bool hasControl = round % 2 == 1;
                        File.WriteAllText(Path.Combine(project.Folder, "ServeTestPage.xaml"), string.Format(page, hasControl ? "<local:ServeTestControl/>" : string.Empty));
                        Dictionary<string, object> result = service.Compile(2, hasControl ? with : without, "ServeTestPage.xaml");
                        Assert.IsTrue((bool)result["Success"], $"round {round}: {ServeProcess.Errors(result)}");
                        string typeInfo = ServeProcess.Files(result).Where(f => f.Key.EndsWith("XamlTypeInfo.g.cs", StringComparison.OrdinalIgnoreCase)).Select(f => f.Value).SingleOrDefault();
                        Assert.IsTrue(round > 1 || (typeInfo ?? string.Empty).Contains("Simple.ServeTestControl"), "the first compile generates XamlTypeInfo with the control");
                        service.Accept();
                        if (round == 10)
                        {
                            warm = service.PrivateBytes();
                        }
                    }
                    long growth = service.PrivateBytes() - warm;
                    Assert.IsTrue(growth < 40L * 1024 * 1024, $"the service grew {growth / 1024 / 1024} MB from compile 10 to compile 40");
                }
            }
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

    // XamlCompiler.exe --serve, driven as a tool drives it: one JSON request per line on stdin, one response per line on
    // stdout (docs\design-notes\xamlcompiler-serve-mode.md).
    internal sealed class ServeProcess : IDisposable
    {
        private static readonly JavaScriptSerializer Json = new JavaScriptSerializer { MaxJsonLength = int.MaxValue };
        private readonly Process _process;
        private readonly StringBuilder _errors = new StringBuilder();
        private int _id;

        public ServeProcess(string inputJson)
        {
            _process = Process.Start(new ProcessStartInfo(Exe, "--serve \"" + inputJson + "\"")
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardInput = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                StandardOutputEncoding = new UTF8Encoding(false),
            });
            _process.ErrorDataReceived += (sender, e) => { lock (_errors) { _errors.AppendLine(e.Data); } };
            _process.BeginErrorReadLine();
        }

        public static string Exe => Path.Combine(Path.GetDirectoryName(typeof(ServeProcess).Assembly.Location), "XamlCompiler.exe");

        // The pages and the application of the build that wrote inputJson, relative to the project.
        public static IEnumerable<string> Pages(string inputJson)
        {
            var inputs = Json.Deserialize<Dictionary<string, object>>(File.ReadAllText(inputJson));
            return new[] { "XamlApplications", "XamlPages" }.SelectMany(name => List(inputs[name]))
                .Select(item => (string)((Dictionary<string, object>)item)["ItemSpec"]);
        }

        public static string Language(string inputJson)
        {
            return (string)Json.Deserialize<Dictionary<string, object>>(File.ReadAllText(inputJson))["Language"];
        }

        public Dictionary<string, object> Compile(int pass, params string[] files)
        {
            return Send(new Dictionary<string, object> { { "Pass", pass }, { "Files", files } });
        }

        // Pass 2 with the project's assembly as an image.
        public Dictionary<string, object> Compile(int pass, byte[] localAssemblyImage, params string[] files)
        {
            return Send(new Dictionary<string, object> { { "Pass", pass }, { "Files", files }, { "LocalAssemblyImage", Convert.ToBase64String(localAssemblyImage) } });
        }

        public void Accept()
        {
            Assert.IsTrue((bool)Send(new Dictionary<string, object> { { "Accept", true } })["Success"]);
        }

        // Pass 1 and pass 2, then Accept. Returns the generated text files, by where the build puts them.
        public Dictionary<string, string> CompileAndAccept(string file)
        {
            var files = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (int pass in new[] { 1, 2 })
            {
                Dictionary<string, object> result = Compile(pass, file);
                Assert.IsTrue((bool)result["Success"], $"{file}, pass {pass}: {Errors(result)}");
                foreach (KeyValuePair<string, string> generated in Files(result))
                {
                    files[generated.Key] = generated.Value;
                }
            }
            Accept();
            return files;
        }

        public static Dictionary<string, string> Files(Dictionary<string, object> result)
        {
            return ((result["Files"] as Dictionary<string, object>) ?? new Dictionary<string, object>())
                .ToDictionary(file => file.Key, file => (string)file.Value, StringComparer.OrdinalIgnoreCase);
        }

        public static string Errors(Dictionary<string, object> result)
        {
            return string.Join(Environment.NewLine, List(result["Diagnostics"]).Cast<Dictionary<string, object>>()
                .Select(d => $"{d["File"]}({d["LineNumber"]}): {d["ErrorCode"]} {d["Message"]}"));
        }

        // A JSON array as JavaScriptSerializer reads it (an ArrayList), or nothing for null.
        public static IEnumerable<object> List(object value)
        {
            return (value as System.Collections.IEnumerable)?.Cast<object>() ?? Enumerable.Empty<object>();
        }

        public long PrivateBytes()
        {
            _process.Refresh();
            return _process.PrivateMemorySize64;
        }

        private Dictionary<string, object> Send(Dictionary<string, object> request)
        {
            request["Id"] = ++_id;
            _process.StandardInput.WriteLine(Json.Serialize(request));
            string line = _process.StandardOutput.ReadLine();
            lock (_errors)
            {
                Assert.IsNotNull(line, "XamlCompiler.exe --serve stopped. " + _errors);
            }
            var response = Json.Deserialize<Dictionary<string, object>>(line);
            Assert.AreEqual(_id, (int)response["Id"]);
            return response;
        }

        public void Dispose()
        {
            _process.StandardInput.Close();
            if (!_process.WaitForExit(30000))
            {
                _process.Kill();
            }
            _process.Dispose();
        }
    }

    // A copy of a built regression project, with the input.json of its build pointing at the copy, so that a test can
    // change its files.
    internal sealed class ServeProject : IDisposable
    {
        private readonly string _codegenPath;

        private ServeProject(string masterDir)
        {
            _codegenPath = CodegenTests.CodegenPath(masterDir);
            string buildInputs = File.ReadAllText(Path.Combine(_codegenPath, "input.json"));
            string projectPath = (string)new JavaScriptSerializer().Deserialize<Dictionary<string, object>>(buildInputs)["ProjectPath"];
            string source = Path.GetDirectoryName(Path.GetFullPath(projectPath));
            Folder = Path.Combine(Path.GetTempPath(), "XamlCompilerServiceTests", Guid.NewGuid().ToString("N"));
            foreach (string file in Directory.GetFiles(source, "*", SearchOption.AllDirectories))
            {
                string copy = Path.Combine(Folder, file.Substring(source.Length + 1));
                Directory.CreateDirectory(Path.GetDirectoryName(copy));
                File.Copy(file, copy);
            }
            InputJson = Path.Combine(Folder, "input.json");
            File.WriteAllText(InputJson, buildInputs.Replace(source.Replace("\\", "\\\\"), Folder.Replace("\\", "\\\\")));
        }

        public static ServeProject CopyOf(string masterDir)
        {
            return new ServeProject(masterDir);
        }

        public string Folder { get; }
        public string InputJson { get; }

        public void Edit(string file, string oldText, string newText)
        {
            string path = Path.Combine(Folder, file);
            string text = File.ReadAllText(path);
            StringAssert.Contains(text, oldText);
            File.WriteAllText(path, text.Replace(oldText, newText));
        }

        // Runs the build's pass 2 again with EnableXamlUpdatableCodegen, as a build that uses XamlCompiler.exe does, with its
        // output in Folder\obj, and points InputJson at that build. The build writes XamlCompileHistory.
        public void BuildWithUpdatableCodegen()
        {
            Run(pass1: false, updatableCodegen: true, compileMode: "RealBuildPass2");
        }

        // Runs one pass of XamlCompiler.exe on the project, with its output in Folder\obj, and points InputJson at it.
        public void Run(bool pass1, bool updatableCodegen, string compileMode)
        {
            var json = new JavaScriptSerializer { MaxJsonLength = int.MaxValue };
            var inputs = json.Deserialize<Dictionary<string, object>>(File.ReadAllText(InputJson));
            string obj = Path.Combine(Folder, "obj");
            inputs["OutputPath"] = obj + "\\";
            inputs["SavedStateFile"] = Path.Combine(obj, "XamlSaveStateFile.xml");
            inputs["EnableXamlUpdatableCodegen"] = updatableCodegen;
            inputs["IsPass1"] = pass1;
            inputs["CompileMode"] = compileMode;
            File.WriteAllText(InputJson, json.Serialize(inputs));
            using (Process build = Process.Start(new ProcessStartInfo(ServeProcess.Exe, $"\"{InputJson}\" \"{Path.Combine(Folder, "output.json")}\"")
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                WorkingDirectory = Folder,
            }))
            {
                build.WaitForExit();
                string output = File.ReadAllText(Path.Combine(Folder, "output.json"));
                Assert.AreEqual(0, build.ExitCode, output);
                Assert.IsFalse(output.Contains("\"Type\":2"), output);
            }
        }

        // A metadata-only image of the project's assembly, as a tool emits it: the project's C#, the build's generated
        // C#, and more sources.
        public byte[] CompileImage(params string[] moreSources)
        {
            var inputs = new JavaScriptSerializer().Deserialize<Dictionary<string, object>>(File.ReadAllText(InputJson));
            IEnumerable<string> code = Directory.GetFiles(Folder, "*.cs", SearchOption.AllDirectories)
                .Concat(Directory.GetFiles(_codegenPath, "*.g*.cs", SearchOption.AllDirectories))
                .Select(File.ReadAllText).Concat(moreSources);
            IEnumerable<MetadataReference> references = ServeProcess.List(inputs["ReferenceAssemblies"]).Cast<Dictionary<string, object>>()
                .Select(r => MetadataReference.CreateFromFile((string)r["ItemSpec"]));
            string name = Path.GetFileNameWithoutExtension((string)ServeProcess.List(inputs["LocalAssembly"]).Cast<Dictionary<string, object>>().First()["ItemSpec"]);
            CSharpCompilation compilation = CSharpCompilation.Create(name, code.Select(c => CSharpSyntaxTree.ParseText(c)), references,
                new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary, allowUnsafe: true));
            using (var stream = new MemoryStream())
            {
                Microsoft.CodeAnalysis.Emit.EmitResult emitted = compilation.Emit(stream, options: new Microsoft.CodeAnalysis.Emit.EmitOptions(metadataOnly: true));
                Assert.IsTrue(emitted.Success, string.Join(Environment.NewLine, emitted.Diagnostics.Where(d => d.Severity == DiagnosticSeverity.Error).Take(10)));
                return stream.ToArray();
            }
        }

        public void Dispose()
        {
            try
            {
                Directory.Delete(Folder, recursive: true);
            }
            catch (IOException)
            {
            }
            catch (UnauthorizedAccessException)
            {
            }
        }
    }
}
