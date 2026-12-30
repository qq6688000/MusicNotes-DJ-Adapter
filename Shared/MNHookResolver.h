#ifndef MN_HOOK_RESOLVER_H
#define MN_HOOK_RESOLVER_H

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <cstring>
#include <string>

// Resolve the compatibility API supplied by the installed injector. Library
// handles intentionally remain open for the lifetime of the installed hooks.
// Never call this resolver from an audio render callback.
using MNHookFunction = void (*)(void *, void *, void **);
inline MNHookFunction MNResolveHookFunction(const void *localAddress,
                                           std::string *backend) {
    auto symbol = [backend](void *handle, const char *name) -> MNHookFunction {
        auto hook = reinterpret_cast<MNHookFunction>(dlsym(handle, "MSHookFunction"));
        if (hook && backend) *backend = name;
        return hook;
    };
    if (auto hook = symbol(RTLD_DEFAULT, "RTLD_DEFAULT")) return hook;
    // Injectors may load their compatibility library with RTLD_LOCAL.
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char *path = _dyld_get_image_name(i);
        if (!path || (!strstr(path, "ellekit") && !strstr(path, "substrate") &&
                      !strstr(path, "substitute"))) continue;
        if (void *handle = dlopen(path, RTLD_NOW | RTLD_NOLOAD)) {
            if (auto hook = symbol(handle, path)) return hook;
            dlclose(handle);
        }
    }
    std::string prefixes[] = {"", "/var/jb", "", ""};
    Dl_info info{};
    if (dladdr(localAddress, &info) && info.dli_fname) {
        std::string path(info.dli_fname);
        auto pos = path.find("/Library/");
        if (pos != std::string::npos) prefixes[2] = path.substr(0, pos);
        pos = path.rfind('/');
        if (pos != std::string::npos) prefixes[3] = path.substr(0, pos) + "/.jbroot";
    }
    const char *suffixes[] = {
        "/usr/lib/libellekit.dylib", "/usr/lib/ellekit/libellekit.dylib",
        "/usr/lib/libsubstrate.dylib", "/usr/lib/libsubstitute.dylib",
        "/Library/Frameworks/CydiaSubstrate.framework/CydiaSubstrate",
        "/basebin/ellekit/libellekit.dylib", "/basebin/libellekit.dylib"
    };
    for (const auto &prefix : prefixes) {
        for (const char *suffix : suffixes) {
            std::string path = prefix + suffix;
            if (void *handle = dlopen(path.c_str(), RTLD_NOW)) {
                if (auto hook = symbol(handle, path.c_str())) return hook;
                dlclose(handle);
            }
        }
    }
    if (backend) *backend = "unavailable";
    return nullptr;
}

#endif
