#version 450
layout(set=0,binding=0) uniform sampler2D frames[5];
layout(location=0) out vec2 edges;

float luma(vec2 uv) {
    return dot(textureLod(frames[0],uv,0).rgb,vec3(.2126,.7152,.0722));
}

// SMAA 1x, west/north edges with local contrast adaptation.
void main() {
    vec2 px=1.0/textureSize(frames[0],0);
    vec2 uv=gl_FragCoord.xy*px, x=vec2(px.x,0), y=vec2(0,px.y);
    float c=luma(uv);
    vec2 adjacent=vec2(luma(uv-x),luma(uv-y));
    vec2 delta=abs(c-adjacent);
    edges=step(vec2(.065),delta);
    if (edges.x+edges.y==0) return;
    vec2 peak=max(delta,abs(c-vec2(luma(uv+x),luma(uv+y))));
    peak=max(peak,abs(adjacent-vec2(luma(uv-2*x),luma(uv-2*y))));
    edges*=step(vec2(.5*max(peak.x,peak.y)),delta);
}
