#pragma once

#include "servers/audio/audio_effect.h"

class AudioEffectAgentDSP : public AudioEffect {
	GDCLASS(AudioEffectAgentDSP, AudioEffect);

	float gain_db = 0.0f;
	float drive = 0.0f;
	float tone = 1.0f;
	float low_cut_hz = 0.0f;
	float mix = 1.0f;

protected:
	static void _bind_methods();

public:
	void set_gain_db(float p_value);
	float get_gain_db() const;
	void set_drive(float p_value);
	float get_drive() const;
	void set_tone(float p_value);
	float get_tone() const;
	void set_low_cut_hz(float p_value);
	float get_low_cut_hz() const;
	void set_mix(float p_value);
	float get_mix() const;

	virtual Ref<AudioEffectInstance> instantiate() override;
	AudioEffectAgentDSP();
};
