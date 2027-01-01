#version 450
layout(set=0,binding=0) uniform sampler2D frames[5];
layout(location=0) out vec4 weights;

vec2 edge(vec2 p) { return textureLod(frames[0],p,0).rg; }

// Search a connected edge in both directions. A perpendicular crossing on
// just one side marks a stair step. Don't round T junctions or long stems.
vec2 area(vec2 p, int axis, vec2 normal, vec2 tangent) {
    int crossAxis=1-axis;
    vec2 span=vec2(0), endHeight=vec2(0);
    for (int side=0;side<2;side++) {
        vec2 d=side==0 ? -tangent : tangent;
        vec2 q=p;
        for (int i=0;i<8;i++) {
            vec2 crossing=side==0 ? q : q+d;
            // One bilinear probe tests both sides; read polarity only
            // at a crossing. Quantize away sub-texel rounding at odd sizes.
            float mean=round(2*edge(crossing-.5*normal)[crossAxis])*.5;
            if (mean>0) {
                endHeight[side]=round(edge(crossing)[crossAxis])-mean;
                break;
            }
            if (edge(q+d)[axis]<.5) break;
            q+=d;
            span[side]++;
        }
    }
    // Integrate the line segment over this pixel analytically (no area LUT).
    float lengthPx=1+span.x+span.y;
    vec2 h=mix(vec2(endHeight.x),vec2(endHeight.y),(span.x+vec2(0,1))/lengthPx);
    if (h.x*h.y<0) {
        vec2 positive=max(h,vec2(0)), negative=min(h,vec2(0));
        return .5*vec2(dot(positive,positive),dot(negative,negative))/abs(h.y-h.x);
    }
    float avg=.5*(h.x+h.y);
    return min(vec2(.35),max(vec2(avg,-avg),vec2(0)));
}

void main() {
    vec2 px=1.0/textureSize(frames[0],0);
    vec2 uv=gl_FragCoord.xy*px, x=vec2(px.x,0), y=vec2(0,px.y);
    vec2 e=edge(uv);
    weights=vec4(0);
    if (e.x>.5) weights.rg=area(uv,0,x,y);
    if (e.y>.5) weights.ba=area(uv,1,y,x);
}
