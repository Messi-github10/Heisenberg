# Windows x64 shader build tools

These two unmodified executables are from the `Bin` directory of the Windows
[LunarG Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) 1.4.357.0.
They run on the build host only and are not deployed with the application.
Both depend on Windows and the Microsoft Visual C++ runtime. Neither requires
another SDK DLL, as checked with `dumpbin /dependents`.

| Imported target | Version reported by the executable |
| --- | --- |
| Heisenberg::glslangValidator | 11:16.4.0 |
| Heisenberg::spirv-val | SPIRV-Tools v2026.3 v2026.3.rc1-0-gb707790a |

The license texts under `licenses/` match the SDK-tag sources of
[glslang](https://github.com/KhronosGroup/glslang/tree/168d452a4f460d24b588fed08477a81c44ee27a1),
[SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools/tree/9a49b0883b9b635689a85b5647dbfcb223268151)
and [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers/tree/29981f65241605e08b0ede4cfeb999fe3b723c6a).
The validator reports a different SPIRV-Tools revision than the standalone
SDK tag. The [reported revision](https://github.com/KhronosGroup/SPIRV-Tools/tree/b707790a898e44038547df54580022fc1cf89c3d)
has the same license. The optional mimalloc notice is retained as in
[the shaderc snapshot](../Shaderc/licenses/SOURCE.md).

Keep the executables in Git LFS and update the SHA-256 inventory in
`manifest.json` together with versions and notices on upgrade.
