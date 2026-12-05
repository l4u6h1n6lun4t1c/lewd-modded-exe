#pragma once
#include "../xrEngine/gamemtllib.h"

class CPhysicsShellHolder;
class CObject;

// LEWD 2026-12-05 (A-10 v18/v19: the whole game mix fell silent after a tower collapse - hundreds of LEWD breakable
// pieces / debris played break + collision sounds and starved the sound targets): a global budget for sounds of
// objects whose visual is under dynamics\lewd_mh / lewd_lb. true = may play.
bool lewd_sound_budget(const CObject* o);

class CPHSoundPlayer
{
	ref_sound m_sound;
	CPhysicsShellHolder* m_object;
public:
	void Play(SGameMtlPair* mtl_pair, const Fvector& pos);
	CPHSoundPlayer(CPhysicsShellHolder* m_object);
	virtual ~CPHSoundPlayer();


private:
};
