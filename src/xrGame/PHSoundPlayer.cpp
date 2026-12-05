#include "stdafx.h"

#include "PHSoundPlayer.h"
#include "PhysicsShellHolder.h"

bool lewd_sound_budget(const CObject* o)
{
	if (!o) return true;
	LPCSTR v = *o->cNameVisual();
	if (!v || (!strstr(v, "lewd_mh") && !strstr(v, "lewd_lb"))) return true;
	static u32 win_t = 0, used = 0;
	const u32 LEWD_SOUNDS_PER_100MS = 6;
	u32 now = Device.dwTimeGlobal;
	if (now - win_t > 100) { win_t = now; used = 0; }
	if (used >= LEWD_SOUNDS_PER_100MS) return false;
	used++;
	return true;
}

CPHSoundPlayer::CPHSoundPlayer(CPhysicsShellHolder* obj)
{
	m_object = obj;
}

CPHSoundPlayer::~CPHSoundPlayer()
{
	m_sound.stop();
	m_object = NULL;
}

void CPHSoundPlayer::Play(SGameMtlPair* mtl_pair, const Fvector& pos)
{
	if (!m_sound._feedback() && lewd_sound_budget(smart_cast<CObject*>(m_object)))
	{
		Fvector vel;
		m_object->PHGetLinearVell(vel);
		if (vel.square_magnitude() > 0.01f)
		{
#ifdef DEBUG
			CLONE_MTL_SOUND_CHECK(m_sound, mtl_pair, CollideSounds);
#endif
			CLONE_MTL_SOUND_DO(m_sound, mtl_pair, CollideSounds);
			m_sound.play_at_pos(smart_cast<CPhysicsShellHolder*>(m_object), pos);
		}
	}
}
