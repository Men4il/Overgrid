using System.IO;
using System.Reflection;
using System.Runtime.Loader;

namespace GridOverlay.Plugins;

/// <summary>
/// Isolated, collectible AssemblyLoadContext per plugin so plugins can ship conflicting
/// library versions without colliding and can be unloaded from memory when disabled.
/// </summary>
public sealed class PluginLoadContext : AssemblyLoadContext
{
    private readonly AssemblyDependencyResolver _resolver;

    public PluginLoadContext(string pluginMainAssemblyPath)
        : base(name: $"GridOverlayPlugin_{Path.GetFileNameWithoutExtension(pluginMainAssemblyPath)}", isCollectible: true)
    {
        _resolver = new AssemblyDependencyResolver(pluginMainAssemblyPath);
    }

    protected override Assembly? Load(AssemblyName assemblyName)
    {
        // Always share the SDK contract assembly with the host so interfaces match identically
        if (string.Equals(assemblyName.Name, "GridOverlay.PluginSdk", StringComparison.OrdinalIgnoreCase))
            return null;

        string? assemblyPath = _resolver.ResolveAssemblyToPath(assemblyName);
        if (assemblyPath != null)
            return LoadFromAssemblyPath(assemblyPath);

        return null;
    }

    protected override IntPtr LoadUnmanagedDll(string unmanagedDllName)
    {
        string? libraryPath = _resolver.ResolveUnmanagedDllToPath(unmanagedDllName);
        if (libraryPath != null)
            return LoadUnmanagedDllFromPath(libraryPath);

        return IntPtr.Zero;
    }
}
