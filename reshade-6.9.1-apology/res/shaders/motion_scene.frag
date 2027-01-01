#version 450
layout(set=0,binding=0) uniform sampler2D frames[5];
layout(location=0) out float accept;

// Shared, current-frame decision for every tile. Reject widespread large
// changes and unreliable matches even if an individual tile happens to fit.
void main() {
    vec3 votes=vec3(0);
    for (int i=0;i<48;i++) {
        vec2 uv=(vec2(i%8,i/8)+.2+.6*fract(float(i)*vec2(.378,.719)))/vec2(8,6);
        vec3 delta=abs(textureLod(frames[0],uv,0).rgb-textureLod(frames[1],uv,0).rgb);
        vec4 f=textureLod(frames[2],uv,0);
        float d=max(max(delta.r,delta.g),delta.b);
        votes+=vec3(min(d,.5),step(.055,d)*(1-f.z),step(2.85,length(f.xy)));
    }
    accept=(votes.x<6.5 && votes.y<14 && votes.z<12) ? 1 : 0;
}
