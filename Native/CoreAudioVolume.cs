using System.Runtime.InteropServices;

namespace GridOverlay.Native;

/// <summary>
/// Pure COM interop for Windows CoreAudio master volume &amp; mute control (no NuGet required).
/// </summary>
public static class CoreAudioVolume
{
    private const int eRender = 0;
    private const int eMultimedia = 1;
    private const uint CLSCTX_ALL = 23;

    [ComImport]
    [Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    private class MMDeviceEnumerator { }

    [Guid("A95664D2-9614-4F35-A746-DE8DB63617E6")]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMMDeviceEnumerator
    {
        int NotImpl1();
        [PreserveSig]
        int GetDefaultAudioEndpoint(int dataFlow, int role, out IMMDevice ppDevice);
    }

    [Guid("D666063F-1587-4E43-81F1-B948E807363F")]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMMDevice
    {
        [PreserveSig]
        int Activate(ref Guid iid, uint dwClsCtx, IntPtr pActivationParams, [MarshalAs(UnmanagedType.IUnknown)] out object ppInterface);
    }

    [Guid("5CDF2C82-841E-4546-9722-0CF74078229A")]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioEndpointVolume
    {
        int NotImpl1();
        int NotImpl2();
        int NotImpl3();
        int NotImpl4();
        [PreserveSig]
        int SetMasterVolumeLevelScalar(float fLevel, ref Guid pguidEventContext);
        int NotImpl5();
        [PreserveSig]
        int GetMasterVolumeLevelScalar(out float pfLevel);
        int NotImpl6();
        int NotImpl7();
        int NotImpl8();
        int NotImpl9();
        [PreserveSig]
        int SetMute([MarshalAs(UnmanagedType.Bool)] bool bMute, ref Guid pguidEventContext);
        [PreserveSig]
        int GetMute([MarshalAs(UnmanagedType.Bool)] out bool pbMute);
    }

    private static IAudioEndpointVolume? GetEndpoint()
    {
        try
        {
            var enumerator = (IMMDeviceEnumerator)new MMDeviceEnumerator();
            int hr = enumerator.GetDefaultAudioEndpoint(eRender, eMultimedia, out var device);
            if (hr != 0 || device == null) return null;

            var iid = typeof(IAudioEndpointVolume).GUID;
            hr = device.Activate(ref iid, CLSCTX_ALL, IntPtr.Zero, out var obj);
            Marshal.ReleaseComObject(device);
            Marshal.ReleaseComObject(enumerator);
            return hr == 0 ? obj as IAudioEndpointVolume : null;
        }
        catch
        {
            return null;
        }
    }

    public static float GetVolume()
    {
        var ep = GetEndpoint();
        if (ep == null) return 0.5f;
        try
        {
            ep.GetMasterVolumeLevelScalar(out float level);
            return Math.Clamp(level, 0f, 1f);
        }
        finally
        {
            Marshal.ReleaseComObject(ep);
        }
    }

    public static void SetVolume(float scalar)
    {
        var ep = GetEndpoint();
        if (ep == null) return;
        try
        {
            var ctx = Guid.Empty;
            ep.SetMasterVolumeLevelScalar(Math.Clamp(scalar, 0f, 1f), ref ctx);
        }
        finally
        {
            Marshal.ReleaseComObject(ep);
        }
    }

    public static bool GetMute()
    {
        var ep = GetEndpoint();
        if (ep == null) return false;
        try
        {
            ep.GetMute(out bool muted);
            return muted;
        }
        finally
        {
            Marshal.ReleaseComObject(ep);
        }
    }

    public static void SetMute(bool muted)
    {
        var ep = GetEndpoint();
        if (ep == null) return;
        try
        {
            var ctx = Guid.Empty;
            ep.SetMute(muted, ref ctx);
        }
        finally
        {
            Marshal.ReleaseComObject(ep);
        }
    }
}
