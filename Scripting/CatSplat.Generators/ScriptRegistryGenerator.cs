using System;
using System.Collections.Generic;
using System.Collections.Immutable;
using System.Globalization;
using System.Linq;
using System.Text;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace CatSplat.Generators;

// Compile-time Roslyn Incremental Source Generator for CatSplat.SDK.
// Emits zero-reflection EntityBehaviour factories, compiled [SerializeField]
// getters/setters (NativeAOT / NetWasm safe), Inspector metadata JSON, and
// live IDE/LSP diagnostics (CSE001-CSE006) for common script authoring errors.
[Generator]
public sealed class ScriptRegistryGenerator : IIncrementalGenerator
{
    private const string DiagnosticCategory = "CatSplat.Scripting";

    private static readonly DiagnosticDescriptor NonPublicSerializeField = new(
        id: "CSE001",
        title: "[SerializeField] on non-public field is ignored",
        messageFormat: "[SerializeField] on non-public field '{0}' in '{1}' is ignored. Make the field public to expose it in the Inspector.",
        category: DiagnosticCategory,
        defaultSeverity: DiagnosticSeverity.Warning,
        isEnabledByDefault: true);

    private static readonly DiagnosticDescriptor StaticOrReadOnlySerializeField = new(
        id: "CSE002",
        title: "[SerializeField] on static or readonly field is ignored",
        messageFormat: "[SerializeField] on static or readonly field '{0}' in '{1}' is ignored. Use a mutable instance field instead.",
        category: DiagnosticCategory,
        defaultSeverity: DiagnosticSeverity.Warning,
        isEnabledByDefault: true);

    private static readonly DiagnosticDescriptor UnsupportedSerializeFieldType = new(
        id: "CSE003",
        title: "[SerializeField] on unsupported field type is ignored",
        messageFormat: "[SerializeField] on field '{0}' of unsupported type '{1}' is ignored. Supported types are float, int, bool, string, System.Numerics.Vector3, and CatSplat.SDK.Color.",
        category: DiagnosticCategory,
        defaultSeverity: DiagnosticSeverity.Warning,
        isEnabledByDefault: true);

    private static readonly DiagnosticDescriptor NonPublicEntityBehaviour = new(
        id: "CSE004",
        title: "Non-public EntityBehaviour will not be registered",
        messageFormat: "EntityBehaviour subclass '{0}' is not public and will not be registered. Make the class public so the Inspector and runtime can instantiate it.",
        category: DiagnosticCategory,
        defaultSeverity: DiagnosticSeverity.Warning,
        isEnabledByDefault: true);

    private static readonly DiagnosticDescriptor MissingParameterlessConstructor = new(
        id: "CSE005",
        title: "EntityBehaviour requires a public parameterless constructor",
        messageFormat: "EntityBehaviour subclass '{0}' has no public parameterless constructor and cannot be instantiated by the runtime. Add 'public {1}() {{ }}'.",
        category: DiagnosticCategory,
        defaultSeverity: DiagnosticSeverity.Error,
        isEnabledByDefault: true);

    private static readonly DiagnosticDescriptor DuplicateBehaviourShortName = new(
        id: "CSE006",
        title: "Duplicate EntityBehaviour short class name",
        messageFormat: "Duplicate EntityBehaviour short name '{0}' (conflicts with '{1}'). Short-name lookups in ScriptComponent will collide; rename one class or reference scripts by full namespace name.",
        category: DiagnosticCategory,
        defaultSeverity: DiagnosticSeverity.Warning,
        isEnabledByDefault: true);

    private sealed class FieldInfo
    {
        public string Name = "";
        public string DisplayName = "";
        public string TypeName = "";
        public float Min = 0f;
        public float Max = 0f;
    }

    private sealed class DiagnosticItem
    {
        public DiagnosticDescriptor Descriptor = null!;
        public Location Location = Location.None;
        public object[] Args = Array.Empty<object>();
    }

    private sealed class CandidateInfo
    {
        public bool ShouldEmit = false;
        public string FullTypeName = "";
        public string ShortName = "";
        public string DisplayName = "";
        public Location TypeLocation = Location.None;
        public List<FieldInfo> Fields = new();
        public List<DiagnosticItem> Diagnostics = new();
    }

    public void Initialize(IncrementalGeneratorInitializationContext context)
    {
        var candidates = context.SyntaxProvider.CreateSyntaxProvider(
            predicate: static (node, _) => node is ClassDeclarationSyntax cds && cds.BaseList != null,
            transform: static (ctx, _) => ExtractCandidate(ctx))
            .Where(static info => info != null)
            .Collect();

        context.RegisterSourceOutput(candidates, static (spc, list) => EmitRegistry(spc, list!));
    }

    private static bool IsSupportedSerializeFieldType(string typeName) =>
        typeName is "float"
            or "bool"
            or "int"
            or "System.Numerics.Vector3"
            or "CatSplat.SDK.Color"
            or "string"
            or "string?";

    private static CandidateInfo? ExtractCandidate(GeneratorSyntaxContext ctx)
    {
        var cds = (ClassDeclarationSyntax)ctx.Node;
        if (ctx.SemanticModel.GetDeclaredSymbol(cds) is not INamedTypeSymbol sym)
            return null;
        if (sym.IsAbstract)
            return null;

        bool derivesFromBehaviour = false;
        for (var b = sym.BaseType; b != null; b = b.BaseType)
        {
            if (b.ToDisplayString() == "CatSplat.SDK.EntityBehaviour")
            {
                derivesFromBehaviour = true;
                break;
            }
        }
        if (!derivesFromBehaviour) return null;

        var typeLoc = cds.Identifier.GetLocation();
        var info = new CandidateInfo
        {
            FullTypeName = sym.ToDisplayString(),
            ShortName = sym.Name,
            DisplayName = sym.Name,
            TypeLocation = typeLoc
        };

        if (sym.DeclaredAccessibility != Accessibility.Public)
        {
            info.Diagnostics.Add(new DiagnosticItem
            {
                Descriptor = NonPublicEntityBehaviour,
                Location = typeLoc,
                Args = new object[] { info.FullTypeName }
            });
            return info;
        }

        bool hasPublicParameterlessCtor = sym.InstanceConstructors.Any(c =>
            c.DeclaredAccessibility == Accessibility.Public && c.Parameters.Length == 0);
        if (!hasPublicParameterlessCtor)
        {
            info.Diagnostics.Add(new DiagnosticItem
            {
                Descriptor = MissingParameterlessConstructor,
                Location = typeLoc,
                Args = new object[] { info.FullTypeName, info.ShortName }
            });
            return info;
        }

        info.ShouldEmit = true;

        var scAttr = sym.GetAttributes().FirstOrDefault(a =>
            a.AttributeClass?.ToDisplayString() == "CatSplat.SDK.ScriptComponentAttribute");
        if (scAttr != null)
        {
            foreach (var named in scAttr.NamedArguments)
            {
                if (named.Key == "DisplayName" && named.Value.Value is string dn && !string.IsNullOrEmpty(dn))
                    info.DisplayName = dn;
            }
        }

        foreach (var member in sym.GetMembers().OfType<IFieldSymbol>())
        {
            var attr = member.GetAttributes().FirstOrDefault(a =>
                a.AttributeClass?.ToDisplayString() == "CatSplat.SDK.SerializeFieldAttribute");
            if (attr == null) continue;

            var fieldLoc = member.Locations.FirstOrDefault() ?? typeLoc;
            if (member.DeclaredAccessibility != Accessibility.Public)
            {
                info.Diagnostics.Add(new DiagnosticItem
                {
                    Descriptor = NonPublicSerializeField,
                    Location = fieldLoc,
                    Args = new object[] { member.Name, info.FullTypeName }
                });
                continue;
            }

            if (member.IsStatic || member.IsReadOnly)
            {
                info.Diagnostics.Add(new DiagnosticItem
                {
                    Descriptor = StaticOrReadOnlySerializeField,
                    Location = fieldLoc,
                    Args = new object[] { member.Name, info.FullTypeName }
                });
                continue;
            }

            string fieldTypeName = member.Type.ToDisplayString();
            if (!IsSupportedSerializeFieldType(fieldTypeName))
            {
                info.Diagnostics.Add(new DiagnosticItem
                {
                    Descriptor = UnsupportedSerializeFieldType,
                    Location = fieldLoc,
                    Args = new object[] { member.Name, fieldTypeName }
                });
                continue;
            }

            var fi = new FieldInfo
            {
                Name = member.Name,
                DisplayName = member.Name,
                TypeName = fieldTypeName
            };
            foreach (var named in attr.NamedArguments)
            {
                if (named.Key == "DisplayName" && named.Value.Value is string dn && !string.IsNullOrEmpty(dn))
                    fi.DisplayName = dn;
                else if (named.Key == "Min" && named.Value.Value is float minV)
                    fi.Min = minV;
                else if (named.Key == "Max" && named.Value.Value is float maxV)
                    fi.Max = maxV;
            }
            info.Fields.Add(fi);
        }
        return info;
    }

    private static string Escape(string s) => s.Replace("\\", "\\\\").Replace("\"", "\\\"");
    private static string FmtFloat(float v) => v.ToString("R", CultureInfo.InvariantCulture) + "f";

    private static void EmitRegistry(SourceProductionContext spc, ImmutableArray<CandidateInfo> candidates)
    {
        if (candidates.IsDefaultOrEmpty) return;

        // Report all per-class and per-field diagnostics first.
        foreach (var c in candidates)
        {
            foreach (var d in c.Diagnostics)
            {
                spc.ReportDiagnostic(Diagnostic.Create(d.Descriptor, d.Location, d.Args));
            }
        }

        // Deduplicate partial declarations by full type name and sort deterministically.
        var behaviours = candidates
            .Where(static c => c.ShouldEmit)
            .GroupBy(static c => c.FullTypeName, StringComparer.Ordinal)
            .Select(static g => g.First())
            .OrderBy(static c => c.FullTypeName, StringComparer.Ordinal)
            .ToList();

        // Detect short-name collisions across namespaces (CSE006).
        var firstByShortName = new Dictionary<string, CandidateInfo>(StringComparer.Ordinal);
        foreach (var b in behaviours)
        {
            if (firstByShortName.TryGetValue(b.ShortName, out var existing))
            {
                spc.ReportDiagnostic(Diagnostic.Create(
                    DuplicateBehaviourShortName,
                    b.TypeLocation,
                    b.ShortName,
                    existing.FullTypeName));
            }
            else
            {
                firstByShortName[b.ShortName] = b;
            }
        }

        if (behaviours.Count == 0) return;

        var sb = new StringBuilder();
        sb.AppendLine("// <auto-generated/>");
        sb.AppendLine("using System.Runtime.CompilerServices;");
        sb.AppendLine("using CatSplat.SDK;");
        sb.AppendLine();
        sb.AppendLine("namespace CatSplat.Generated;");
        sb.AppendLine();
        sb.AppendLine("public static class ScriptRegistry");
        sb.AppendLine("{");
        sb.AppendLine("    [ModuleInitializer]");
        sb.AppendLine("    public static void RegisterAll()");
        sb.AppendLine("    {");
        foreach (var b in behaviours)
        {
            sb.AppendLine($"        RuntimeBridge.RegisterFactory(\"{b.ShortName}\", static () => new global::{b.FullTypeName}());");
            sb.AppendLine($"        RuntimeBridge.RegisterFactory(\"{b.FullTypeName}\", static () => new global::{b.FullTypeName}());");
            sb.AppendLine($"        RuntimeBridge.RegisterBehaviourInfo(\"{b.FullTypeName}\", \"{b.ShortName}\", \"{Escape(b.DisplayName)}\");");

            foreach (var f in b.Fields)
            {
                string dn = Escape(f.DisplayName);
                if (f.TypeName == "float")
                {
                    sb.AppendLine($"        RuntimeBridge.RegisterFloatField(\"{b.FullTypeName}\", \"{f.Name}\", \"{dn}\", {FmtFloat(f.Min)}, {FmtFloat(f.Max)}, static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                    sb.AppendLine($"        RuntimeBridge.RegisterFloatField(\"{b.ShortName}\", \"{f.Name}\", \"{dn}\", {FmtFloat(f.Min)}, {FmtFloat(f.Max)}, static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                }
                else if (f.TypeName == "bool")
                {
                    sb.AppendLine($"        RuntimeBridge.RegisterBoolField(\"{b.FullTypeName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                    sb.AppendLine($"        RuntimeBridge.RegisterBoolField(\"{b.ShortName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                }
                else if (f.TypeName == "int")
                {
                    sb.AppendLine($"        RuntimeBridge.RegisterIntField(\"{b.FullTypeName}\", \"{f.Name}\", \"{dn}\", {FmtFloat(f.Min)}, {FmtFloat(f.Max)}, static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                    sb.AppendLine($"        RuntimeBridge.RegisterIntField(\"{b.ShortName}\", \"{f.Name}\", \"{dn}\", {FmtFloat(f.Min)}, {FmtFloat(f.Max)}, static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                }
                else if (f.TypeName == "System.Numerics.Vector3")
                {
                    sb.AppendLine($"        RuntimeBridge.RegisterVec3Field(\"{b.FullTypeName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                    sb.AppendLine($"        RuntimeBridge.RegisterVec3Field(\"{b.ShortName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                }
                else if (f.TypeName == "CatSplat.SDK.Color")
                {
                    sb.AppendLine($"        RuntimeBridge.RegisterColorField(\"{b.FullTypeName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                    sb.AppendLine($"        RuntimeBridge.RegisterColorField(\"{b.ShortName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name}, static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                }
                else if (f.TypeName == "string" || f.TypeName == "string?")
                {
                    sb.AppendLine($"        RuntimeBridge.RegisterStringField(\"{b.FullTypeName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name} ?? \"\", static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                    sb.AppendLine($"        RuntimeBridge.RegisterStringField(\"{b.ShortName}\", \"{f.Name}\", \"{dn}\", static inst => ((global::{b.FullTypeName})inst).{f.Name} ?? \"\", static (inst, v) => ((global::{b.FullTypeName})inst).{f.Name} = v);");
                }
            }
        }
        sb.AppendLine("    }");
        sb.AppendLine();
        sb.Append("    public const string MetadataJson = \"[");
        for (int i = 0; i < behaviours.Count; ++i)
        {
            var b = behaviours[i];
            if (i > 0) sb.Append(",");
            sb.Append("{\\\"type\\\":\\\"").Append(b.FullTypeName).Append("\\\",\\\"fields\\\":[");
            for (int f = 0; f < b.Fields.Count; ++f)
            {
                if (f > 0) sb.Append(",");
                sb.Append("{\\\"name\\\":\\\"").Append(b.Fields[f].Name)
                  .Append("\\\",\\\"displayName\\\":\\\"").Append(Escape(b.Fields[f].DisplayName))
                  .Append("\\\",\\\"type\\\":\\\"").Append(b.Fields[f].TypeName).Append("\\\"}");
            }
            sb.Append("]}");
        }
        sb.AppendLine("]\";");
        sb.AppendLine("}");

        spc.AddSource("CatSplatGeneratedRegistry.g.cs", sb.ToString());
    }
}
