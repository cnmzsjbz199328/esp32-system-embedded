import os
Import("env")

# Automatically prepend MinGW/GCC binary path to PlatformIO build environment
mingw_bin = "C:/msys64/mingw64/bin"
if os.path.exists(mingw_bin):
    env.PrependENVPath("PATH", mingw_bin)

# Static link C++ runtime & GCC libs so compiled executable requires zero external DLLs at runtime
env.Append(LINKFLAGS=["-static-libgcc", "-static-libstdc++", "-static"])
