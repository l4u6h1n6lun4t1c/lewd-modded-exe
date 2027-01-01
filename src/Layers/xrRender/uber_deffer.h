#pragma once

// _pspec_fallback (LEWD B10e): when the final pixel shader file built from _pspec does not exist, the same name is
// built from _pspec_fallback instead (an optional shader family, e.g. the "tree_trunk" PS of the LEWD Burnt Trees add-on)
void uber_deffer(CBlender_Compile& C, bool hq, LPCSTR _vspec, LPCSTR _pspec, BOOL _aref, LPCSTR _detail_replace = 0,
                 bool DO_NOT_FINISH = false, bool DO_NOT_WRITE = false, LPCSTR _pspec_fallback = 0);
void uber_shadow(CBlender_Compile& C, LPCSTR _vspec);
