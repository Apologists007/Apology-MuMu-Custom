#version 450
layout(set=0,binding=0) uniform sampler2D frames[5];
layout(location=0) out vec4 flow;
const vec3 Y=vec3(.2126,.7152,.0722);
vec2 px;

// The center probe catches edges between the outer taps of a 4x4 tile. Work in backward pixel offsets.
vec4 patchY(int frame,vec2 p) {
    return vec4(dot(textureLod(frames[frame],p+.85*px*vec2(-1,-1),0).rgb,Y),
                dot(textureLod(frames[frame],p+1.65*px*vec2( 1,-1),0).rgb,Y),
                dot(textureLod(frames[frame],p+1.65*px*vec2(-1, 1),0).rgb,Y),
                dot(textureLod(frames[frame],p+.85*px*vec2( 1, 1),0).rgb,Y));
}

void main() {
    px=1.0/textureSize(frames[0],0);
    vec2 p=gl_FragCoord.xy*4*px;
    vec4 c=patchY(0,p);
    float mid=dot(textureLod(frames[0],p,0).rgb,Y);
    float base=dot(abs(c-patchY(1,p)),vec4(.2))+.2*abs(mid-dot(textureLod(frames[1],p,0).rgb,Y));
    float contrast=max(max(c.x,c.y),max(c.z,c.w))-min(min(c.x,c.y),min(c.z,c.w));
    flow=vec4(0,0,1-smoothstep(.01,.04,base),base);
    if (base<.008 || contrast<.018) return;

    float best=base, second=base;
    vec2 offset=vec2(0), runnerUp=vec2(0);
    // Prefer nearby matches. Resolve the fine neighbourhood of a two-pixel
    // search, including fractional drift on the last iteration.
    for (float stepPx=2;stepPx>=.5;stepPx*=.5) {
        vec2 origin=offset;
        // Four axial probes for coarse and subpixel search, eight for
        // the integer refinement. A clean match needs no fractional search.
        if (stepPx<1 && best-.003*dot(offset,offset)<.002) break;
        for (int i=0;i<9;i++) {
            if (i==4 || (stepPx!=1 && i%2==0)) continue;
            vec2 d=origin+stepPx*vec2(i%3-1,i/3-1);
            vec2 q=p+d*px;
            float cost=dot(abs(c-patchY(1,q)),vec4(.2))+.2*abs(mid-dot(textureLod(frames[1],q,0).rgb,Y))+.003*dot(d,d);
            if (cost<best) {
                second=best;
                runnerUp=offset;
                best=cost;
                offset=d;
            } else if (cost<second) {
                second=cost;
                runnerUp=d;
            }
        }
    }
    float fit=1-smoothstep(.018,.085,best-.003*dot(offset,offset));
    // The aperture problem produces ties along a straight line. A nearby
    // match with the same normal is safe, competing directions are not.
    float unique=distance(offset,runnerUp)<.8 && dot(offset,runnerUp)>0 ?
        1 : smoothstep(.0002,.003,second-best);
    float confidence=fit*unique*smoothstep(.002,.025,base-best);
    if (dot(offset,offset)>0) flow=vec4(offset,confidence,base);
}
