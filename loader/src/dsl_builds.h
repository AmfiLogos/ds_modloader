// Known GameAssembly builds (arm64 slice LC_UUID; patching and re-signing do not change it).
// The loader stays inactive on any other build. No cave addresses: the engine maps its own region.
#pragma once
typedef struct { const char *uuid, *build; } DSLBuild;
static const DSLBuild DSL_BUILDS[] = {
    { "3C5DD8BD-E371-3C0E-A674-A81042B0AC9F", "25846389" },
    { "C717376C-518E-3DBA-9405-3560978CC671", "27316807" },
    { "73FC0E1E-1523-302E-B031-8DB5DF7695A4", "27498443" },
    { "7E9F35FE-88DA-3F24-8F5F-D518638DAD7C", "27594528" },
#ifdef DSL_TEST
#include "test_builds.inc"      /* host test only: the fake GameAssembly */
#endif
};
