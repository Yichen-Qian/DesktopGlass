# DesktopGlass 2.0.1 architecture

The shipped application builds from `Native/` (WinForms and native Windows UI
material integration). `src/GlassRuntime/`, when present in a local checkout,
is a separate experimental engine; it is not a dependency of this release.

| Area | Owns |
| --- | --- |
| `BackdropCapture` | Screen sampling, pixel acquisition and bitmap lifetime. |
| `BackdropFrame` | Exact frame header, bounded private reuse pool, valid payload and ownership. |
| `PanelObservation` | Optional capture result and disposal of observations discarded after navigation, reconnection or shutdown. |
| `StartMaterialSession`, `GlassFramePublisher` | Host coordination and publication of the valid frame bytes in the existing shared-memory protocol. |
| `StartMaterialSource/` | Native host linkage, acrylic-to-transparent backplate handling, and the existing optical renderer. |
| `Tests/` and `Packaging/` | Offline regression tests and package creation, separate from normal application startup. |

The capture worker owns its result until the session consumes or discards it.
Only the valid frame bytes are published, even if a rented buffer is larger.
A detached worker result is disposed on completion; no frame is returned to
the pool while the writer still reads it. Frames larger than 8 MiB bypass the
pool so large allocations are not retained. The pool is private to this module
and a capture overwrites all bytes it publishes.

No rendering or capture cadence changes are intended in 2.0.1. Temporary
in-product test switches and the Quick Settings file trace have been removed
from the release. The actual transparent background, reacquisition, transition,
restore and original optical paths remain. The public release still uses the
2.0 preference structure and material protocol.

```powershell
dotnet run --project .\Tests\DesktopGlass.Tests.csproj -c Release
dotnet run --project .\Tests\DesktopGlass.Tests.csproj -c Release -- --benchmark
pwsh -File .\Native\Build-DesktopGlass.ps1 -OutputDirectory .\artifacts\release -Verify
```

The buffer benchmark measures managed allocation for the frame buffer only.
It is not an end-to-end measurement of capture speed, process memory or FPS.
