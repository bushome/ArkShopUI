#pragma once

// Bridge to the ASA Permissions plugin (Permissions.dll).
//
// The function is looked up in the loaded Permissions.dll at runtime (GetProcAddress) instead of being
// linked through an import library, so no Permissions.lib is needed to build and none is shipped. The
// name is the decorated (mangled) export name of the function in Permissions.dll:
//   ?GetPlayerGroups@Permissions@@YA?AV?$TArray@VFString@@V?$TSizedDefaultAllocator@$0CA@@@@@AEBVFString@@@Z
// To check it against an installed Permissions.dll:  dumpbin /exports Permissions.dll | findstr Permissions@@

#include "API/ARK/Ark.h"

namespace PermissionsApi
{
    // The player's permanent groups, their tribe's groups and any timed groups that are active right now.
    using GetPlayerGroupsFn = TArray<FString> (*)(const FString& eos_id);

    constexpr const char* kGetPlayerGroups =
        "?GetPlayerGroups@Permissions@@YA?AV?$TArray@VFString@@V?$TSizedDefaultAllocator@$0CA@@@@@AEBVFString@@@Z";

    enum class Status { NotLoaded, MissingExport, Ready };

    struct Result
    {
        Status status = Status::NotLoaded;
        GetPlayerGroupsFn get_player_groups = nullptr;
    };

    // Looks the function up once Permissions.dll is in the process. Until then it reports NotLoaded and
    // tries again on the next call, because the server API may load this plugin before Permissions.
    inline Result Resolve()
    {
        static GetPlayerGroupsFn function = nullptr;
        static bool resolved = false;
        if (resolved)
            return { function != nullptr ? Status::Ready : Status::MissingExport, function };

        const HMODULE module = GetModuleHandleW(L"Permissions.dll");
        if (module == nullptr)
            return {};

        function = reinterpret_cast<GetPlayerGroupsFn>(reinterpret_cast<void*>(GetProcAddress(module, kGetPlayerGroups)));
        resolved = true;
        return { function != nullptr ? Status::Ready : Status::MissingExport, function };
    }
}
