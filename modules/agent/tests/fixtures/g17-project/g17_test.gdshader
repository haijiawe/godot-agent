shader_type spatial;
render_mode unshaded;

uniform vec4 tint : source_color = vec4(1.0, 1.0, 1.0, 1.0);
uniform float roughness_value = 0.5;
uniform sampler2D albedo_tex : source_color;

void fragment() {
	ALBEDO = tint.rgb * texture(albedo_tex, UV).rgb;
	ROUGHNESS = roughness_value;
}
