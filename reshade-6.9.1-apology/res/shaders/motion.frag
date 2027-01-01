#version 450
// 0 raw, 1 previous (accumulated only in blend mode), 2 tile motion,
// 3 frame validity, 4 SMAA weights. Unused descriptors alias raw.
layout(set=0,binding=0) uniform sampler2D frames[5];
layout(push_constant) uniform Settings {
    float blur;
    float blend;
    int temporal;
    int spatial; // 1 sharpen only, 2 SMAA and sharpen
};
layout(location=0) out vec4 color;

vec3 raw(vec2 p) { return textureLod(frames[0],p,0).rgb; }
float peak(vec3 v) { return max(max(v.x,v.y),v.z); }

vec3 neighborhood(vec2 p,vec2 x,vec2 y,vec3 c) {
    vec4 w=textureLod(frames[4],p,0);
    w.g=textureLod(frames[4],p+x,0).g;
    w.a=textureLod(frames[4],p+y,0).a;
    bool horiz=max(w.r,w.g)>max(w.b,w.a);
    vec2 a=horiz ? w.rg : w.ba;
    vec2 d=horiz ? x : y;
    if (a.x+a.y<.001) return c;
    return (a.x*raw(p-a.x*d)+a.y*raw(p+a.y*d))/(a.x+a.y);
}

void main() {
    vec2 size=textureSize(frames[0],0), px=1.0/size, p=gl_FragCoord.xy*px;
    vec2 x=vec2(px.x,0), y=vec2(0,px.y);
    color=textureLod(frames[0],p,0);
    vec3 c=color.rgb;
    float guard=smoothstep(14,25,length(gl_FragCoord.xy-.5*size));
    bool useHistory=temporal!=0 && texelFetch(frames[3],ivec2(0),0).r>.5;
    if (spatial==0 && blend<=0 && !useHistory && blur<=0) return;
    vec3 lo=c, hi=c;
    if (spatial!=0 || useHistory) {
        vec3 l=raw(p-x), r=raw(p+x), t=raw(p-y), b=raw(p+y);
        lo=min(c,min(min(l,r),min(t,b)));
        hi=max(c,max(max(l,r),max(t,b)));
        if (spatial!=0) {
            vec3 aa=spatial==2 ? neighborhood(p,x,y,c) : c;
            float gain=.16*(1-smoothstep(.10,.45,peak(hi-lo)));
            // Bound overshoot in every channel and fade out on text/reticles.
            vec3 detail=clamp(gain*(c-.25*(l+r+t+b)),vec3(-.018),vec3(.018));
            color.rgb=mix(c,clamp(aa+detail,lo,hi),guard);
        }
    }
    if (blend>0) {
        color.rgb=mix(color.rgb,textureLod(frames[1],p,0).rgb,blend);
        return;
    }
    if ((blur<=0 && !useHistory) || guard==0) return;
    vec4 f=texelFetch(frames[2],ivec2(gl_FragCoord.xy)/4,0);
    if (f.z<.12) return;
    vec2 prev=p+px*f.xy;
    if (any(lessThan(prev,vec2(0))) || any(greaterThan(prev,vec2(1)))) return;
    vec3 history=textureLod(frames[1],prev,0).rgb;
    float confidence=f.z*guard*(1-smoothstep(.045,.17,peak(abs(c-history))));
    if (confidence<=0) return;
    float moving=smoothstep(.12,1.0,length(f.xy));
    if (useHistory) {
        float detail=smoothstep(.015,.12,peak(hi-lo));
        float weight=.32*confidence*detail*(1-smoothstep(1.6,2.9,length(f.xy)));
        if (blur>0) weight*=1-moving;
        color.rgb=mix(c,clamp(history,lo,hi),weight);
    }
    if (blur>0 && moving>0) {
        float change=peak(abs(c-textureLod(frames[1],p,0).rgb));
        vec2 d=px*f.xy*blur;
        vec3 taps=raw(p+d)+raw(p-d)+2*(raw(p+.5*d)+raw(p-.5*d));
        float amount=.74*confidence*moving*smoothstep(.012,.09,change);
        color.rgb=mix(color.rgb,taps/6,amount);
    }
}
