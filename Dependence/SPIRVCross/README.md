# SPIRV-Cross core for Windows x64

The headers and two static libraries are unmodified files from the Windows
[LunarG Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) 1.4.357.0.
The headers under `Include/spirv_cross` were compared byte-for-byte to
[KhronosGroup/SPIRV-Cross at vulkan-sdk-1.4.357.0](https://github.com/KhronosGroup/SPIRV-Cross/tree/6c09849fe88c48eaed08413aa022aaa136a3a057).
The SDK libraries in `Lib` use the MSVC dynamic CRT, verified with
`dumpbin /directives`. Only the core library is provided.

| Configuration | Imported file | Runtime |
| --- | --- | --- |
| Debug | windows/debug/lib/spirv-cross-cored.lib | /MDd |
| Release, RelWithDebInfo, MinSizeRel | windows/lib/spirv-cross-core.lib | /MD |

Link `Heisenberg::SpirvCrossCore` privately for SPIR-V reflection. The library
is statically linked, so there is no additional runtime DLL. Deployment copies
the notices under `licenses/` alongside the application. The headers retain
their original copyright notices. The license texts are from the upstream
tag above.

Update the headers and both libraries together, keep the libraries in Git
LFS and update the SHA-256 inventory in `manifest.json`.
