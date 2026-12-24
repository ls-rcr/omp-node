#pragma once

// Invalidates cached Pawn public-function index lookups used by CallPublic.
// Must be called whenever a Pawn script (re)loads/unloads so stale indices
// from a previous script instance are never reused.
void ClearScriptingPublicCache();
