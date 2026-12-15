# TracyClient for Heisenberg

Windows x64, VS 2026 MSVC 19.52, Tracy 0.15.0 at 2388205c734a67141f124e3c68e8f0eb5793432e.
Use a Viewer from the same commit. Connect manually to 127.0.0.1. LAN discovery is disabled.

Include from the root CMakeLists.txt before adding Framework and UserInterface.

```cmake
option(HEISENBERG_ENABLE_TRACY "Enable Tracy instrumentation" OFF)
if(HEISENBERG_ENABLE_TRACY)
    include(Dependence/Tracy/Tracy.cmake)
endif()
```

After creating HeisenbergFramework in Framework/CMakeLists.txt:

```cmake
if(HEISENBERG_ENABLE_TRACY)
    target_link_libraries(HeisenbergFramework PUBLIC Tracy::TracyClient)
endif()
```

After creating MainApp in UserInterface/CMakeLists.txt:

```cmake
if(HEISENBERG_ENABLE_TRACY)
    heisenberg_deploy_tracy(MainApp)
endif()
```

Repeat the deployment call for instrumented test executables. The imported target selects the DLL and import library for each configuration and propagates TRACY_IMPORTS and profiling definitions. Do not compile TracyClient.cpp again.

Include <tracy/Tracy.hpp>. Call tracy::StartupProfiler() only when --PerformanceAnalyze is present. Guard instrumentation until startup. Stop instrumented threads and destroy GPU contexts before tracy::ShutdownProfiler(). Include <volk.h> before <tracy/TracyVulkan.hpp>.

To rebuild from the pinned Tracy checkout in PowerShell:

```powershell
cmake -S . -B out -G "Visual Studio 18 2026" -A x64 -DTRACY_STATIC=OFF -DTRACY_ENABLE=ON -DTRACY_MANUAL_LIFETIME=ON -DTRACY_ON_DEMAND=ON -DTRACY_ONLY_LOCALHOST=ON -DTRACY_NO_BROADCAST=ON
foreach ($cfg in 'Debug','RelWithDebInfo','Release') {
    cmake --build out --config $cfg --target TracyClient
    cmake --install out --config $cfg --prefix "$PWD/out/windows"
    if ($cfg -ne 'Release') { Copy-Item "out/$cfg/TracyClient.pdb" "out/windows/bin/$cfg" }
}
```

Replace this package's windows directory with out/windows. Retain LICENSE and Tracy.cmake.
