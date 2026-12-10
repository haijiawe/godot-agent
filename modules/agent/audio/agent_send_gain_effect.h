#pragma once

#include "servers/audio/audio_effect.h"

class AudioEffectAgentSendGain : public AudioEffect {
	GDCLASS(AudioEffectAgentSendGain, AudioEffect);

	float gain_db = 0.0f;

protected:
	static void _bind_methods();

public:
	void set_gain_db(float p_value);
	float get_gain_db() const;

	virtual Ref<AudioEffectInstance> instantiate() override;
	AudioEffectAgentSendGain();
};
