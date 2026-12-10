#include "audio/agent_send_gain_effect.h"

#include "core/object/class_db.h"

class AudioEffectAgentSendGainInstance : public AudioEffectInstance {
	GDCLASS(AudioEffectAgentSendGainInstance, AudioEffectInstance);

public:
	Ref<AudioEffectAgentSendGain> base;
	float current_gain = 1.0f;

	virtual void process(const AudioFrame *p_src_frames, AudioFrame *p_dst_frames, int p_frame_count) override {
		const float target = base.is_valid() ? Math::db_to_linear(base->get_gain_db()) : 1.0f;
		const float step = (target - current_gain) / float(MAX(1, p_frame_count));
		float gain = current_gain;
		for (int i = 0; i < p_frame_count; i++) {
			p_dst_frames[i] = p_src_frames[i] * gain;
			gain += step;
		}
		current_gain = target;
	}
};

void AudioEffectAgentSendGain::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_gain_db", "value"), &AudioEffectAgentSendGain::set_gain_db);
	ClassDB::bind_method(D_METHOD("get_gain_db"), &AudioEffectAgentSendGain::get_gain_db);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "gain_db", PROPERTY_HINT_RANGE, "-80,24,0.01,suffix:dB"), "set_gain_db", "get_gain_db");
}

void AudioEffectAgentSendGain::set_gain_db(float p_value) {
	gain_db = CLAMP(p_value, -80.0f, 24.0f);
}

float AudioEffectAgentSendGain::get_gain_db() const {
	return gain_db;
}

Ref<AudioEffectInstance> AudioEffectAgentSendGain::instantiate() {
	Ref<AudioEffectAgentSendGainInstance> instance;
	instance.instantiate();
	instance->base = Ref<AudioEffectAgentSendGain>(this);
	instance->current_gain = Math::db_to_linear(gain_db);
	return instance;
}

AudioEffectAgentSendGain::AudioEffectAgentSendGain() {
}
