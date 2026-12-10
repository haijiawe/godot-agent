#include "audio/agent_dsp_effect.h"

#include <cmath>

#include "core/object/class_db.h"
#include "servers/audio/audio_server.h"

class AudioEffectAgentDSPInstance : public AudioEffectInstance {
	GDCLASS(AudioEffectAgentDSPInstance, AudioEffectInstance);

public:
	Ref<AudioEffectAgentDSP> base;

private:
	float lowpass_state[2] = { 0.0f, 0.0f };
	float lowcut_state[2] = { 0.0f, 0.0f };

	static float _process_channel(float p_input, float p_gain, float p_drive, float p_lowpass_alpha,
			float p_lowcut_alpha, float p_mix, float &r_lowpass, float &r_lowcut) {
		float value = p_input * p_gain;
		if (p_drive > 0.0001f) {
			const float pre = 1.0f + p_drive * 12.0f;
			value = std::tanh(value * pre) / std::tanh(pre);
		}
		r_lowpass += p_lowpass_alpha * (value - r_lowpass);
		value = r_lowpass;
		if (p_lowcut_alpha > 0.00001f) {
			r_lowcut += p_lowcut_alpha * (value - r_lowcut);
			value -= r_lowcut;
		}
		return p_input + (value - p_input) * p_mix;
	}

public:
	virtual void process(const AudioFrame *p_src_frames, AudioFrame *p_dst_frames, int p_frame_count) override {
		if (base.is_null()) {
			for (int i = 0; i < p_frame_count; i++) {
				p_dst_frames[i] = p_src_frames[i];
			}
			return;
		}
		const float sample_rate = MAX(1.0f, float(AudioServer::get_singleton() != nullptr ? AudioServer::get_singleton()->get_mix_rate() : 44100.0));
		const float gain = Math::db_to_linear(base->get_gain_db());
		const float drive = CLAMP(base->get_drive(), 0.0f, 1.0f);
		const float tone = CLAMP(base->get_tone(), 0.0f, 1.0f);
		const float low_cut = CLAMP(base->get_low_cut_hz(), 0.0f, sample_rate * 0.45f);
		const float mix = CLAMP(base->get_mix(), 0.0f, 1.0f);
		const float tone_hz = 200.0f * std::pow(100.0f, tone);
		const float lowpass_alpha = 1.0f - std::exp(-2.0f * Math::PI * tone_hz / sample_rate);
		const float lowcut_alpha = low_cut > 0.0f ? 1.0f - std::exp(-2.0f * Math::PI * low_cut / sample_rate) : 0.0f;
		for (int i = 0; i < p_frame_count; i++) {
			AudioFrame frame;
			frame.left = _process_channel(p_src_frames[i].left, gain, drive, lowpass_alpha, lowcut_alpha, mix, lowpass_state[0], lowcut_state[0]);
			frame.right = _process_channel(p_src_frames[i].right, gain, drive, lowpass_alpha, lowcut_alpha, mix, lowpass_state[1], lowcut_state[1]);
			p_dst_frames[i] = frame;
		}
	}
};

void AudioEffectAgentDSP::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_gain_db", "value"), &AudioEffectAgentDSP::set_gain_db);
	ClassDB::bind_method(D_METHOD("get_gain_db"), &AudioEffectAgentDSP::get_gain_db);
	ClassDB::bind_method(D_METHOD("set_drive", "value"), &AudioEffectAgentDSP::set_drive);
	ClassDB::bind_method(D_METHOD("get_drive"), &AudioEffectAgentDSP::get_drive);
	ClassDB::bind_method(D_METHOD("set_tone", "value"), &AudioEffectAgentDSP::set_tone);
	ClassDB::bind_method(D_METHOD("get_tone"), &AudioEffectAgentDSP::get_tone);
	ClassDB::bind_method(D_METHOD("set_low_cut_hz", "value"), &AudioEffectAgentDSP::set_low_cut_hz);
	ClassDB::bind_method(D_METHOD("get_low_cut_hz"), &AudioEffectAgentDSP::get_low_cut_hz);
	ClassDB::bind_method(D_METHOD("set_mix", "value"), &AudioEffectAgentDSP::set_mix);
	ClassDB::bind_method(D_METHOD("get_mix"), &AudioEffectAgentDSP::get_mix);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "gain_db", PROPERTY_HINT_RANGE, "-60,24,0.01,suffix:dB"), "set_gain_db", "get_gain_db");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drive", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_drive", "get_drive");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "tone", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_tone", "get_tone");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "low_cut_hz", PROPERTY_HINT_RANGE, "0,2000,1,suffix:Hz"), "set_low_cut_hz", "get_low_cut_hz");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mix", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_mix", "get_mix");
}

void AudioEffectAgentDSP::set_gain_db(float p_value) {
	gain_db = CLAMP(p_value, -60.0f, 24.0f);
}

float AudioEffectAgentDSP::get_gain_db() const {
	return gain_db;
}

void AudioEffectAgentDSP::set_drive(float p_value) {
	drive = CLAMP(p_value, 0.0f, 1.0f);
}

float AudioEffectAgentDSP::get_drive() const {
	return drive;
}

void AudioEffectAgentDSP::set_tone(float p_value) {
	tone = CLAMP(p_value, 0.0f, 1.0f);
}

float AudioEffectAgentDSP::get_tone() const {
	return tone;
}

void AudioEffectAgentDSP::set_low_cut_hz(float p_value) {
	low_cut_hz = CLAMP(p_value, 0.0f, 2000.0f);
}

float AudioEffectAgentDSP::get_low_cut_hz() const {
	return low_cut_hz;
}

void AudioEffectAgentDSP::set_mix(float p_value) {
	mix = CLAMP(p_value, 0.0f, 1.0f);
}

float AudioEffectAgentDSP::get_mix() const {
	return mix;
}

Ref<AudioEffectInstance> AudioEffectAgentDSP::instantiate() {
	Ref<AudioEffectAgentDSPInstance> instance;
	instance.instantiate();
	instance->base = Ref<AudioEffectAgentDSP>(this);
	return instance;
}

AudioEffectAgentDSP::AudioEffectAgentDSP() {
}
