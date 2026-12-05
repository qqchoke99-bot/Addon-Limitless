// Throwaway translation unit that gives libtacz_android.so a DT_NEEDED entry on
// libpreloader.so.
//
// LeviLauncher opens every mod with System.load() *before* it calls
// System.loadLibrary("preloader"), so a mod that merely has an undefined
// pl::memory::hook dies inside dlopen with
//
//   dlopen failed: cannot locate symbol
//   "_ZN2pl6memory4hookEPvS1_PS1_NS0_12HookPriorityE"
//   referenced by ".../libtacz_android.so"
//
// Linking the real preloader (what the working Android ports do) records a
// DT_NEEDED, and the dynamic linker then loads the launcher's bundled
// libpreloader.so as a dependency and resolves the symbol from it. Building the
// whole preloader here is not practical (it pulls in EGL/GLESv3/lunasvg), so
// this stub carries the same SONAME and defines nothing; the real library is
// supplied by the launcher's APK at runtime.
extern "C" void taczPreloaderStubAnchor() {}
