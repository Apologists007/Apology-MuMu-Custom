#version 450
layout(set = 0, binding = 0) uniform sampler2D frames[2];
layout(push_constant) uniform Settings { float strength; };
layout(location = 0) out vec4 color;

float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 current(vec2 uv) { return textureLod(frames[0], uv, 0.0).rgb; }

void main()
{
    vec2 size = vec2(textureSize(frames[0], 0));
    vec2 pixel = 1.0 / size;
    vec2 uv = gl_FragCoord.xy * pixel;
    color = textureLod(frames[0], uv, 0.0);
    // Leave the guest crosshair and stationary UI sharp.
    float guard = smoothstep(14.0, 24.0, length(gl_FragCoord.xy - 0.5 * size));
    float delta = abs(luminance(color.rgb - textureLod(frames[1], uv, 0.0).rgb));
    if (delta < 0.012 || guard == 0.0) return;

    // Normal component of optical flow from temporal contrast and the local
    // spatial gradient. Only current-frame samples contribute to the output.
    vec2 dx = vec2(1.5 * pixel.x, 0.0);
    vec2 dy = vec2(0.0, 1.5 * pixel.y);
    vec2 grad = vec2(luminance(current(uv + dx) - current(uv - dx)),
                     luminance(current(uv + dy) - current(uv - dy)));
    float g2 = dot(grad, grad);
    float radius = min(3.5, 3.0 * delta * inversesqrt(g2 + 0.01));
    vec2 stepUV = pixel * grad * inversesqrt(g2 + 0.0025) * radius * strength;
    vec3 sides = current(uv + stepUV) + current(uv - stepUV);
    sides += 2.0 * (current(uv + 0.5 * stepUV) + current(uv - 0.5 * stepUV));
    color.rgb = mix(color.rgb, sides / 6.0, 0.70 * guard * smoothstep(0.012, 0.10, delta));
}
