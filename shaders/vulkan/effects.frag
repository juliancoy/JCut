#version 450
layout(location = 0) in vec2 v_texCoord;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D u_texture;
layout(set = 0, binding = 1) uniform sampler2D u_curve_lut;
layout(set = 0, binding = 2) uniform sampler2D u_mask;
layout(set = 0, binding = 3) uniform sampler2D u_mask_curve_lut;
layout(set = 0, binding = 4) uniform FrameUniforms {
    vec4 outputSizeAndInverse;
    vec4 backgroundShadows;
    vec4 backgroundMidtones;
    vec4 backgroundHighlights;
    vec4 backgroundGrade; // xyz = brightness, contrast, saturation
    vec4 effectParams; // x=intensity/scale, y=count/radius, z=animation phase, w=spacing
    vec4 effectDomain; // xy=min, zw=size; w < 0 applies mask matte for object-domain draws
    vec4 effectMaskDomain; // normalized mask-content crop for object-domain matte sampling
    vec4 surfaceWarp; // x=mode, y=amount, z=radius, w=phase radians; used by vertex shader
    vec4 surfaceGrid; // x=segments; used by vertex shader
} frame;
layout(push_constant) uniform Push {
    mat4 u_mvp;
    float u_brightness;
    float u_contrast;
    float u_saturation;
    float u_opacity;
    vec4 u_shadows;    // rgb = shadows, a = curve LUT enabled; edge fill uses rgba = source rect
    vec4 u_midtones;   // rgb = midtones; edge fill uses x = edge px, y = progressive, z = power; a = mask feather radius
    vec4 u_highlights; // rgb = highlights, a = mask feather gamma; negative a = background fill mode
} pc;

float lumaOf(vec3 rgb) {
    return dot(rgb, vec3(0.2126, 0.7152, 0.0722));
}

vec3 applyCurveLut(vec3 rgb, bool maskCurveEnabled) {
    float rr = maskCurveEnabled
        ? texture(u_mask_curve_lut, vec2(clamp(rgb.r, 0.0, 1.0), 0.5)).r
        : texture(u_curve_lut, vec2(clamp(rgb.r, 0.0, 1.0), 0.5)).r;
    float gg = maskCurveEnabled
        ? texture(u_mask_curve_lut, vec2(clamp(rgb.g, 0.0, 1.0), 0.5)).g
        : texture(u_curve_lut, vec2(clamp(rgb.g, 0.0, 1.0), 0.5)).g;
    float bb = maskCurveEnabled
        ? texture(u_mask_curve_lut, vec2(clamp(rgb.b, 0.0, 1.0), 0.5)).b
        : texture(u_curve_lut, vec2(clamp(rgb.b, 0.0, 1.0), 0.5)).b;
    rgb = vec3(rr, gg, bb);
    float curveLuma = lumaOf(rgb);
    float remappedLuma = maskCurveEnabled
        ? texture(u_mask_curve_lut, vec2(clamp(curveLuma, 0.0, 1.0), 0.5)).a
        : texture(u_curve_lut, vec2(clamp(curveLuma, 0.0, 1.0), 0.5)).a;
    if (curveLuma > 0.0001) {
        rgb *= remappedLuma / curveLuma;
    } else {
        rgb = vec3(remappedLuma);
    }
    return rgb;
}

vec3 hueShiftRgb(vec3 rgb, float hueTurns) {
    float angle = hueTurns * 6.28318530718;
    vec3 axis = vec3(0.57735026919);
    float cosine = cos(angle);
    float sine = sin(angle);
    return clamp(rgb * cosine +
                 cross(axis, rgb) * sine +
                 axis * dot(axis, rgb) * (1.0 - cosine),
                 vec3(0.0),
                 vec3(1.0));
}

float softMaskShadow(vec2 uv, float radiusPixels) {
    vec2 texel = 1.0 / max(vec2(1.0), vec2(textureSize(u_mask, 0)));
    vec2 nearOffset = texel * min(max(radiusPixels, 0.0), 96.0) * 0.35;
    vec2 farOffset = texel * min(max(radiusPixels, 0.0), 96.0) * 0.75;
    float value = texture(u_mask, uv).r * 0.20;
    value += texture(u_mask, uv + vec2( nearOffset.x, 0.0)).r * 0.08;
    value += texture(u_mask, uv + vec2(-nearOffset.x, 0.0)).r * 0.08;
    value += texture(u_mask, uv + vec2(0.0,  nearOffset.y)).r * 0.08;
    value += texture(u_mask, uv + vec2(0.0, -nearOffset.y)).r * 0.08;
    value += texture(u_mask, uv + vec2( nearOffset.x,  nearOffset.y)).r * 0.05;
    value += texture(u_mask, uv + vec2(-nearOffset.x,  nearOffset.y)).r * 0.05;
    value += texture(u_mask, uv + vec2( nearOffset.x, -nearOffset.y)).r * 0.05;
    value += texture(u_mask, uv + vec2(-nearOffset.x, -nearOffset.y)).r * 0.05;
    value += texture(u_mask, uv + vec2( farOffset.x, 0.0)).r * 0.04;
    value += texture(u_mask, uv + vec2(-farOffset.x, 0.0)).r * 0.04;
    value += texture(u_mask, uv + vec2(0.0,  farOffset.y)).r * 0.04;
    value += texture(u_mask, uv + vec2(0.0, -farOffset.y)).r * 0.04;
    return clamp(value / 0.88, 0.0, 1.0);
}

vec2 textureInteriorClamp(vec2 uv) {
    vec2 texSize = vec2(textureSize(u_texture, 0));
    vec2 halfTexel = 0.5 / max(vec2(1.0), texSize);
    vec2 low = min(halfTexel, vec2(0.5));
    vec2 high = max(vec2(1.0) - halfTexel, low);
    return clamp(uv, low, high);
}

float hash21(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}

vec2 rotate2(vec2 p, float angle) {
    float c = cos(angle);
    float s = sin(angle);
    return mat2(c, -s, s, c) * p;
}

vec2 sourceMosaicMicroUv(vec2 screenUv, int mode, float density, float phase) {
    vec2 uv = screenUv;
    if (mode == 40) {
        float row = floor(uv.y * density);
        uv.x += mod(row, 2.0) * 0.5 / density;
    } else if (mode == 41) {
        uv.x += floor(uv.y * density * 0.8660254) * 0.5 / density;
        uv.y *= 0.8660254;
    } else if (mode == 42) {
        vec2 p = screenUv - vec2(0.5);
        float radius = length(p) * 2.0;
        float angle = atan(p.y, p.x) / 6.28318530718 + 0.5;
        uv = vec2(angle * density, radius * density * 0.72);
    } else if (mode == 43) {
        vec2 p = screenUv - vec2(0.5);
        float flow = sin(p.y * 9.0 + phase * 1.7) * 0.16 +
                     cos(p.x * 7.0 - phase * 1.3) * 0.10;
        uv = screenUv + vec2(flow, -flow * 0.45);
    }

    vec2 tile = floor(uv * density);
    vec2 local = fract(uv * density) - vec2(0.5);
    float jitter = hash21(tile);
    float angle = (jitter - 0.5) * 0.75 + phase * 0.08;
    local = rotate2(local, angle);
    local = clamp(local * (0.88 + hash21(tile + 13.17) * 0.18) + vec2(0.5),
                  vec2(0.0),
                  vec2(1.0));
    vec2 sourceOffset = vec2(hash21(tile + 3.1), hash21(tile + 9.7));
    return fract(sourceOffset + local * 0.62);
}

vec2 generatedEffectDomainSize() {
    return max(vec2(abs(frame.effectDomain.z), abs(frame.effectDomain.w)),
               vec2(0.0001));
}

vec2 generatedEffectDomainUv(vec2 screenUv) {
    return (screenUv - frame.effectDomain.xy) / generatedEffectDomainSize();
}

vec2 generatedEffectDomainSourceUv(vec2 domainUv) {
    return frame.effectDomain.xy + domainUv * generatedEffectDomainSize();
}

bool generatedEffectAppliesMaskMatte() {
    return frame.effectDomain.w < 0.0;
}

vec2 generatedEffectMaskUv(vec2 screenUv) {
    vec2 domainUv = generatedEffectDomainUv(screenUv);
    vec2 maskSize = max(abs(frame.effectMaskDomain.zw), vec2(0.0001));
    return frame.effectMaskDomain.xy + domainUv * maskSize;
}

vec2 generatedEffectMaskDomainUv(vec2 domainUv) {
    vec2 maskSize = max(abs(frame.effectMaskDomain.zw), vec2(0.0001));
    return frame.effectMaskDomain.xy + domainUv * maskSize;
}

float periodicOriginalWeight(float phase) {
    float wrapped = fract(phase);
    float edgeDistance = min(wrapped, 1.0 - wrapped);
    return 1.0 - smoothstep(0.0, 0.14, edgeDistance);
}

vec3 adaptToMosaicGuide(vec3 micro,
                        vec3 guide,
                        float lumaMatch,
                        float hueMatch) {
    float microLum = max(lumaOf(micro), 0.01);
    float guideLum = max(lumaOf(guide), 0.01);
    vec3 lumaAdapted = micro * clamp(guideLum / microLum, 0.25, 4.0);
    vec3 guideChroma = guide / guideLum;
    vec3 hueAdapted = guideChroma * max(lumaOf(lumaAdapted), 0.01);
    return clamp(mix(micro, mix(lumaAdapted, hueAdapted, hueMatch), lumaMatch),
                 vec3(0.0),
                 vec3(1.0));
}

vec4 samplePostGradeTexture(vec2 uv) {
    vec4 sampleColor = texture(u_texture, uv);
    vec3 rgb = sampleColor.rgb;
    float luminance = lumaOf(rgb);
    float shadowWeight = pow(1.0 - luminance, 2.0);
    float midtoneWeight = 1.0 - abs(luminance - 0.5) * 2.0;
    float highlightWeight = pow(luminance, 2.0);
    rgb *= 1.0 + frame.backgroundShadows.rgb * shadowWeight;
    vec3 midtoneAdjust = frame.backgroundMidtones.rgb * midtoneWeight;
    rgb.r = pow(max(rgb.r, 0.0), 1.0 / max(0.0001, 1.0 + midtoneAdjust.r));
    rgb.g = pow(max(rgb.g, 0.0), 1.0 / max(0.0001, 1.0 + midtoneAdjust.g));
    rgb.b = pow(max(rgb.b, 0.0), 1.0 / max(0.0001, 1.0 + midtoneAdjust.b));
    rgb += frame.backgroundHighlights.rgb * highlightWeight;
    if (frame.backgroundShadows.a > 0.5 &&
        frame.backgroundShadows.a < 1.5) {
        rgb = applyCurveLut(rgb, false);
    }
    rgb = ((rgb - 0.5) * frame.backgroundGrade.y) +
          0.5 + vec3(frame.backgroundGrade.x);
    float gradedLuma = lumaOf(rgb);
    rgb = mix(vec3(gradedLuma), rgb, frame.backgroundGrade.z);
    sampleColor.rgb = clamp(rgb, vec3(0.0), vec3(1.0));
    return sampleColor;
}

float treatedMaskValue(vec2 uv) {
    float maskValue = clamp(texture(u_mask, uv).r, 0.0, 1.0);
    // Quantized binary mattes and GPU filtering can leave sub-code-value
    // residue in nominally black regions. Gamma falloff below 1.0 would
    // amplify that residue into a visible full-frame grade. Keep the zero
    // region exact while retaining the intentionally feathered boundary.
    maskValue = maskValue <= (1.0 / 255.0) ? 0.0 : maskValue;
    float packedFalloff = max(pc.u_highlights.a, 0.1);
    int falloff = int(floor(packedFalloff / 10.0));
    float power = clamp(packedFalloff - float(falloff) * 10.0, 0.1, 5.0);
    if (falloff == 0) {
        maskValue = pow(maskValue, 1.0 / power);
    } else if (falloff == 2) {
        maskValue = smoothstep(0.0, 1.0, maskValue);
    } else if (falloff == 3) {
        float t = maskValue;
        maskValue = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
    } else if (falloff == 4) {
        maskValue = 0.5 - 0.5 * cos(maskValue * 3.14159265359);
    } else if (falloff == 5) {
        const float k = 4.0;
        float lo = exp(-k);
        maskValue = (exp(-k * (1.0 - maskValue) * (1.0 - maskValue)) - lo) / (1.0 - lo);
    }
    return maskValue;
}

float maskEdgeWeight(float maskValue) {
    float amount = clamp(frame.effectParams.x, 0.0, 1.0);
    if (amount <= 0.0) {
        return 0.0;
    }
    float width = clamp(frame.effectParams.y, 0.001, 2.0);
    float gamma = clamp(frame.effectParams.z, 0.1, 8.0);
    float distanceFromBoundary = abs(maskValue - 0.5);
    float band = 1.0 - smoothstep(0.0, width, distanceFromBoundary);
    return amount * pow(clamp(band, 0.0, 1.0), gamma);
}

vec2 safeClampRange(vec2 value, vec2 low, vec2 high) {
    vec2 safeLow = min(low, high);
    vec2 safeHigh = max(low, high);
    return clamp(value, safeLow, safeHigh);
}

vec2 rotatedDirection(vec2 direction, float angle) {
    float cosine = cos(angle);
    float sine = sin(angle);
    return vec2(cosine * direction.x - sine * direction.y,
                sine * direction.x + cosine * direction.y);
}

vec2 superellipseDirection(vec2 polarDirection) {
    vec2 squared = polarDirection * polarDirection;
    float norm = sqrt(sqrt(
        squared.x * squared.x +
        squared.y * squared.y));
    return polarDirection / max(0.000001, norm);
}

vec4 sampleBidirectionalRing(vec2 polarDirection,
                             float sampleRadius,
                             vec2 sampleMin,
                             vec2 sampleMax,
                             vec2 sampleSpan,
                             vec2 sampleHalfTexel) {
    vec2 sourceUv =
        vec2(0.5) + superellipseDirection(polarDirection) * sampleRadius * 0.5;
    vec2 mappedUv = sampleMin + sourceUv * sampleSpan;
    return samplePostGradeTexture(
        safeClampRange(mappedUv,
                       sampleMin + sampleHalfTexel,
                       sampleMax - sampleHalfTexel));
}

vec4 bidirectionalSampleToPremultiplied(vec4 sampleColor) {
    // Some decoded video surfaces carry useful RGB with an unset alpha
    // channel. Treat those as opaque before filtering, while preserving real
    // transparent texels.
    if (sampleColor.a <= 0.0001 &&
        max(max(sampleColor.r, sampleColor.g), sampleColor.b) > 0.0001) {
        sampleColor.a = 1.0;
    }
    sampleColor.rgb *= sampleColor.a;
    return sampleColor;
}

vec4 sampleBidirectionalReconstructionBand(vec2 polarDirection,
                                           float sampleRadius,
                                           float angularStep,
                                           vec2 sampleMin,
                                           vec2 sampleMax,
                                           vec2 sampleSpan,
                                           vec2 sampleHalfTexel) {
    vec4 result = bidirectionalSampleToPremultiplied(
        sampleBidirectionalRing(
            polarDirection,
            sampleRadius,
            sampleMin,
            sampleMax,
            sampleSpan,
            sampleHalfTexel)) * 0.4;
    result += bidirectionalSampleToPremultiplied(
        sampleBidirectionalRing(
            rotatedDirection(polarDirection, angularStep),
            sampleRadius,
            sampleMin,
            sampleMax,
            sampleSpan,
            sampleHalfTexel)) * 0.2;
    result += bidirectionalSampleToPremultiplied(
        sampleBidirectionalRing(
            rotatedDirection(polarDirection, -angularStep),
            sampleRadius,
            sampleMin,
            sampleMax,
            sampleSpan,
            sampleHalfTexel)) * 0.2;
    result += bidirectionalSampleToPremultiplied(
        sampleBidirectionalRing(
            rotatedDirection(polarDirection, 2.0 * angularStep),
            sampleRadius,
            sampleMin,
            sampleMax,
            sampleSpan,
            sampleHalfTexel)) * 0.1;
    result += bidirectionalSampleToPremultiplied(
        sampleBidirectionalRing(
            rotatedDirection(polarDirection, -2.0 * angularStep),
            sampleRadius,
            sampleMin,
            sampleMax,
            sampleSpan,
            sampleHalfTexel)) * 0.1;
    if (result.a > 0.0001) {
        result.rgb /= result.a;
    }
    return result;
}

vec4 blurredFillSample(vec2 uv) {
    vec2 texelSize = 1.0 / vec2(textureSize(u_texture, 0));
    float radius = abs(pc.u_midtones.a);
    vec4 sum = vec4(0.0);
    float weightSum = 0.0;
    for (int y = -4; y <= 4; y++) {
        for (int x = -4; x <= 4; x++) {
            float dist2 = float((x * x) + (y * y));
            float weight = 1.0 / (1.0 + dist2 * 0.28);
            vec2 sampleCoord = textureInteriorClamp(uv + vec2(float(x), float(y)) * texelSize * radius * 0.62);
            sum += samplePostGradeTexture(sampleCoord) * weight;
            weightSum += weight;
        }
    }
    return sum / max(0.0001, weightSum);
}

vec4 edgeStretchFillSample(vec2 uv) {
    vec2 center = pc.u_shadows.xy;
    float inverseWidth = max(0.0001, abs(pc.u_shadows.z));
    float signedInverseHeight = abs(pc.u_shadows.w) < 0.0001
        ? 0.0001
        : pc.u_shadows.w;
    vec2 texSize = vec2(textureSize(u_texture, 0));
    vec2 halfTexel = 0.5 / max(vec2(1.0), texSize);
    vec2 rawValidMin = pc.u_highlights.xy;
    vec2 rawValidMax = vec2(pc.u_highlights.z, pc.u_midtones.w);
    vec2 sampleMin = clamp(min(rawValidMin, rawValidMax), vec2(0.0), vec2(1.0));
    vec2 sampleMax = clamp(max(rawValidMin, rawValidMax), sampleMin, vec2(1.0));
    vec2 validSpan = max(sampleMax - sampleMin, vec2(0.0));
    vec2 sampleSpan = max(validSpan, vec2(1.0) / max(vec2(1.0), texSize));
    vec2 frameOutputSize = frame.outputSizeAndInverse.xy;
    float outputAspect = frameOutputSize.x / max(1.0, frameOutputSize.y);
    vec2 delta = vec2((uv.x - center.x) * outputAspect, uv.y - center.y);
    float angle = pc.u_midtones.y;
    float cosine = cos(angle);
    float sine = sin(angle);
    vec2 unrotated = vec2(cosine * delta.x + sine * delta.y,
                          -sine * delta.x + cosine * delta.y);
    vec2 sourceUv = vec2(unrotated.x * inverseWidth + 0.5,
                         unrotated.y * signedInverseHeight + 0.5);
    vec2 originalSourceUv = sourceUv;
    bool insideClipBounds = originalSourceUv.x >= 0.0 && originalSourceUv.x <= 1.0 &&
                            originalSourceUv.y >= 0.0 && originalSourceUv.y <= 1.0;
    vec2 edgePixelBasis = texSize * sampleSpan;
    vec2 edgeSpan = safeClampRange(vec2(max(1.0, pc.u_midtones.x)) /
                                       max(vec2(1.0), edgePixelBasis),
                                   halfTexel,
                                   vec2(1.0) - halfTexel);
    bool progressive = pc.u_highlights.a < -2.5;
    float power = max(0.25, pc.u_midtones.z);

    if (progressive && insideClipBounds) {
        return vec4(0.0);
    }

    if (progressive && (sourceUv.x < 0.0 || sourceUv.x > 1.0 ||
                        sourceUv.y < 0.0 || sourceUv.y > 1.0)) {
        // Trace from the transformed media center through this fragment in
        // screen space.  The first intersection is the exact visible media
        // edge; the second is the canvas edge.  This keeps the scan direction
        // independent of clip rotation and placement.
        vec2 localFromCenter = unrotated;
        vec2 edgeRatioAtFragment = abs(localFromCenter) *
            (2.0 * vec2(inverseWidth, abs(signedInverseHeight)));
        float outsideScale = max(edgeRatioAtFragment.x, edgeRatioAtFragment.y);
        float mediaEdgeScale = 1.0 / max(1.0, outsideScale);
        vec2 mediaEdgeLocal = localFromCenter * mediaEdgeScale;

        vec2 ray = delta;
        float canvasScaleX = ray.x > 0.0
            ? ((1.0 - center.x) * outputAspect) / max(0.0001, ray.x)
            : (-center.x * outputAspect) / min(-0.0001, ray.x);
        float canvasScaleY = ray.y > 0.0
            ? (1.0 - center.y) / max(0.0001, ray.y)
            : (-center.y) / min(-0.0001, ray.y);
        float canvasEdgeScale = min(canvasScaleX, canvasScaleY);
        float fillT = clamp((1.0 - mediaEdgeScale) /
                                max(0.0001, canvasEdgeScale - mediaEdgeScale),
                            0.0,
                            1.0);
        float scanT = pow(fillT, power);
        sourceUv = mediaEdgeLocal * vec2(inverseWidth, signedInverseHeight) + 0.5;

        vec2 edgeRatio = abs(mediaEdgeLocal) *
            (2.0 * vec2(inverseWidth, abs(signedInverseHeight)));
        if (edgeRatio.x >= edgeRatio.y) {
            sourceUv.x = mediaEdgeLocal.x < 0.0
                ? mix(halfTexel.x, edgeSpan.x, scanT)
                : mix(1.0 - halfTexel.x, 1.0 - edgeSpan.x, scanT);
        } else {
            sourceUv.y = mediaEdgeLocal.y * signedInverseHeight < 0.0
                ? mix(halfTexel.y, edgeSpan.y, scanT)
                : mix(1.0 - halfTexel.y, 1.0 - edgeSpan.y, scanT);
        }
    } else {
        if (sourceUv.x < 0.0) {
            float fillT = clamp(-sourceUv.x, 0.0, 1.0);
            sourceUv.x = mix(halfTexel.x, edgeSpan.x, fillT);
        } else if (sourceUv.x > 1.0) {
            float fillT = clamp(sourceUv.x - 1.0, 0.0, 1.0);
            sourceUv.x = mix(1.0 - halfTexel.x, 1.0 - edgeSpan.x, fillT);
        }
        if (sourceUv.y < 0.0) {
            float fillT = clamp(-sourceUv.y, 0.0, 1.0);
            sourceUv.y = mix(halfTexel.y, edgeSpan.y, fillT);
        } else if (sourceUv.y > 1.0) {
            float fillT = clamp(sourceUv.y - 1.0, 0.0, 1.0);
            sourceUv.y = mix(1.0 - halfTexel.y, 1.0 - edgeSpan.y, fillT);
        }
    }
    vec2 sampleHalfTexel = min(halfTexel, sampleSpan * 0.5);
    vec2 mappedUv = sampleMin + sourceUv * sampleSpan;
    return samplePostGradeTexture(
        safeClampRange(mappedUv, sampleMin + sampleHalfTexel, sampleMax - sampleHalfTexel));
}

vec4 progressiveBidirectionalEdgeStretchSample(vec2 uv) {
    vec2 center = pc.u_shadows.xy;
    float inverseWidth = max(0.0001, abs(pc.u_shadows.z));
    float signedInverseHeight = abs(pc.u_shadows.w) < 0.0001
        ? 0.0001
        : pc.u_shadows.w;
    vec2 texSize = vec2(textureSize(u_texture, 0));
    vec2 halfTexel = 0.5 / max(vec2(1.0), texSize);
    vec2 rawValidMin = pc.u_highlights.xy;
    vec2 rawValidMax = vec2(pc.u_highlights.z, pc.u_midtones.w);
    vec2 sampleMin = clamp(min(rawValidMin, rawValidMax), vec2(0.0), vec2(1.0));
    vec2 sampleMax = clamp(max(rawValidMin, rawValidMax), sampleMin, vec2(1.0));
    vec2 sampleSpan = max(sampleMax - sampleMin,
                          vec2(1.0) / max(vec2(1.0), texSize));
    vec2 validTexturePixels = max(vec2(1.0), texSize * sampleSpan);
    vec2 frameOutputSize = frame.outputSizeAndInverse.xy;
    float outputAspect = frameOutputSize.x / max(1.0, frameOutputSize.y);
    vec2 delta = vec2((uv.x - center.x) * outputAspect, uv.y - center.y);
    float angle = pc.u_midtones.y;
    float cosine = cos(angle);
    float sine = sin(angle);
    vec2 unrotated = vec2(cosine * delta.x + sine * delta.y,
                          -sine * delta.x + cosine * delta.y);

    // Use a fourth-order superellipse: it follows a rectangular frame closely
    // while rounding the corner transitions that cause radial wedge seams.
    // The clip's outer source band and the surrounding canvas share this one
    // continuous radial map.
    vec2 normalizedSource = 2.0 *
        vec2(unrotated.x * inverseWidth,
             unrotated.y * signedInverseHeight);
    vec2 squaredSource = normalizedSource * normalizedSource;
    float radius = sqrt(sqrt(
        squaredSource.x * squaredSource.x +
        squaredSource.y * squaredSource.y));
    if (radius <= 0.000001) {
        return vec4(0.0);
    }
    vec2 polarDirection = normalize(normalizedSource);
    vec2 direction = superellipseDirection(polarDirection);
    float boundaryPixelRadius = length(direction * validTexturePixels * 0.5);
    float edgePixels = clamp(pc.u_midtones.x, 1.0, 512.0);

    float rayX = delta.x;
    float rayY = delta.y;
    float canvasScaleX = rayX > 0.0
        ? ((1.0 - center.x) * outputAspect) / max(0.0001, rayX)
        : (-center.x * outputAspect) / min(-0.0001, rayX);
    float canvasScaleY = rayY > 0.0
        ? (1.0 - center.y) / max(0.0001, rayY)
        : (-center.y) / min(-0.0001, rayY);
    float canvasScale = min(canvasScaleX, canvasScaleY);
    float canvasRadius = max(radius, radius * canvasScale);

    // A one-pixel source band cannot be expanded across hundreds of output
    // pixels without turning individual edge texels into large radial wedges.
    // Grow the reconstruction band with the actual canvas expansion, capped at
    // one fifth of the source radius. The explicit Edge Width remains the
    // minimum artistic width.
    float automaticBandFraction = clamp(
        (canvasRadius - 1.0) / 24.0,
        0.0,
        0.2);
    float effectiveBandPixels = max(
        edgePixels,
        boundaryPixelRadius * automaticBandFraction);
    float coreRadius = clamp(
        1.0 - effectiveBandPixels / max(1.0, boundaryPixelRadius),
        0.05,
        0.995);
    float stretchT = clamp(
        (radius - coreRadius) / max(0.0001, canvasRadius - coreRadius),
        0.0,
        1.0);
    float sampleRadius = mix(
        coreRadius,
        1.0,
        pow(stretchT, max(0.25, pc.u_midtones.z)));
    vec2 sampleHalfTexel = min(halfTexel, sampleSpan * 0.5);
    float angularStep = clamp(
        max(1.0, effectiveBandPixels * 0.25) /
            max(1.0, boundaryPixelRadius),
        0.001,
        0.12);
    vec4 result = sampleBidirectionalReconstructionBand(
        polarDirection,
        sampleRadius,
        angularStep,
        sampleMin,
        sampleMax,
        sampleSpan,
        sampleHalfTexel);

    // Feather the overlay in from the protected core.  At the clip boundary
    // it is fully opaque, so the same warped sample continues outside without
    // exposing a hard foreground/background join.
    float featherWidth = max(0.002, (1.0 - coreRadius) * 0.25);
    float overlayAlpha = smoothstep(
        coreRadius,
        min(1.0, coreRadius + featherWidth),
        radius);
    if (result.a <= 0.0001 &&
        max(max(result.r, result.g), result.b) > 0.0001) {
        result.a = 1.0;
    }
    result.a *= overlayAlpha;
    return result;
}

float mirroredCoord(float t) {
    float wrapped = mod(abs(t), 2.0);
    return wrapped <= 1.0 ? wrapped : 2.0 - wrapped;
}

vec4 mirrorFillSample(vec2 uv) {
    vec2 center = pc.u_shadows.xy;
    float inverseWidth = max(0.0001, abs(pc.u_shadows.z));
    float signedInverseHeight = abs(pc.u_shadows.w) < 0.0001 ? 0.0001 : pc.u_shadows.w;
    vec2 frameOutputSize = frame.outputSizeAndInverse.xy;
    float outputAspect = frameOutputSize.x / max(1.0, frameOutputSize.y);
    vec2 delta = vec2((uv.x - center.x) * outputAspect, uv.y - center.y);
    float angle = pc.u_midtones.y;
    float cosine = cos(angle);
    float sine = sin(angle);
    vec2 unrotated = vec2(cosine * delta.x + sine * delta.y,
                          -sine * delta.x + cosine * delta.y);
    vec2 sourceUv = vec2(unrotated.x * inverseWidth + 0.5,
                         unrotated.y * signedInverseHeight + 0.5);
    vec2 validMin = clamp(pc.u_highlights.xy, vec2(0.0), vec2(1.0));
    vec2 validMax = clamp(vec2(pc.u_highlights.z, pc.u_midtones.w), validMin, vec2(1.0));
    vec2 validUv = validMin + vec2(mirroredCoord(sourceUv.x), mirroredCoord(sourceUv.y)) *
                                      max(validMax - validMin, vec2(0.0001));
    return samplePostGradeTexture(textureInteriorClamp(validUv));
}

vec4 tileFillSample(vec2 uv) {
    vec2 center = pc.u_shadows.xy;
    float inverseWidth = max(0.0001, abs(pc.u_shadows.z));
    float signedInverseHeight = abs(pc.u_shadows.w) < 0.0001 ? 0.0001 : pc.u_shadows.w;
    vec2 frameOutputSize = frame.outputSizeAndInverse.xy;
    float outputAspect = frameOutputSize.x / max(1.0, frameOutputSize.y);
    vec2 delta = vec2((uv.x - center.x) * outputAspect, uv.y - center.y);
    float angle = pc.u_midtones.y;
    float cosine = cos(angle);
    float sine = sin(angle);
    vec2 unrotated = vec2(cosine * delta.x + sine * delta.y,
                          -sine * delta.x + cosine * delta.y);
    vec2 sourceUv = vec2(unrotated.x * inverseWidth + 0.5,
                         unrotated.y * signedInverseHeight + 0.5);
    vec2 validMin = clamp(pc.u_highlights.xy, vec2(0.0), vec2(1.0));
    vec2 validMax = clamp(vec2(pc.u_highlights.z, pc.u_midtones.w), validMin, vec2(1.0));
    vec2 validUv = validMin + fract(sourceUv) *
                                      max(validMax - validMin, vec2(0.0001));
    return samplePostGradeTexture(textureInteriorClamp(validUv));
}

vec2 recursiveZoomVariantUv(vec2 uv,
                             float scale,
                             float zoomPhase,
                             float motionPhase,
                             int mode) {
    vec2 centered = uv - vec2(0.5);
    float spacing = clamp(frame.effectParams.w, 0.1, 8.0);
    float density = clamp(frame.effectParams.y, 1.0, 96.0);
    float sectors = clamp(floor(density + 0.5), 2.0, 96.0);
    const float tau = 6.28318530718;

    if (mode == 31) { // Recursive zoom tunnel
        float r = max(length(centered), 0.0001);
        float a = atan(centered.y, centered.x);
        return vec2(fract(a / tau + 0.5 + motionPhase * 0.35),
                    fract(-log(r) * 0.22 * spacing + zoomPhase));
    }
    if (mode == 32) { // Recursive zoom mirror box
        vec2 box = centered * scale + vec2(0.5);
        return vec2(mirroredCoord(box.x), mirroredCoord(box.y));
    }
    if (mode == 33) { // Recursive zoom spiral
        float r = max(length(centered), 0.0001);
        float a = atan(centered.y, centered.x) +
                  log(r) * spacing +
                  motionPhase * tau;
        float rr = mirroredCoord(r * scale) * 0.5;
        return vec2(0.5) + vec2(cos(a), sin(a)) * rr;
    }
    if (mode == 34) { // Recursive zoom kaleidoscope
        float r = length(centered) * scale;
        float a = atan(centered.y, centered.x) + motionPhase * tau * 0.5;
        float wedge = tau / sectors;
        a = abs(mod(a + wedge * 0.5, wedge) - wedge * 0.5);
        return vec2(0.5) + vec2(cos(a), sin(a)) * mirroredCoord(r) * 0.5;
    }
    if (mode == 35) { // Recursive zoom radial repeat
        float r = length(centered) * scale;
        float a = atan(centered.y, centered.x) + motionPhase * tau * 0.25;
        float wedge = tau / sectors;
        a = mod(a + wedge * 0.5, wedge) - wedge * 0.5;
        return vec2(0.5) + vec2(cos(a), sin(a)) * fract(r);
    }
    if (mode == 36) { // Recursive zoom pixel mosaic
        float cells = clamp(floor(density * 0.75 + spacing * 2.0), 2.0, 128.0);
        vec2 tiled = fract(centered * scale + vec2(0.5));
        return (floor(tiled * cells) + vec2(0.5)) / cells;
    }

    return fract(centered * scale + vec2(0.5));
}

float perceptualRecursiveTileZoomPhase(float zoomPhase) {
    float phase = clamp(zoomPhase, 0.0, 1.0);
    float eased = phase * phase * (3.0 - 2.0 * phase);
    // Keep most of the response linear so keyframed effect zoom feels flat,
    // but temper the endpoints enough to prevent visible popping at the exact
    // source-image anchors.
    return mix(phase, eased, 0.28);
}

vec4 objectRecursiveZoomTileSample(vec2 uv) {
    vec2 domainUv = generatedEffectDomainUv(uv);
    float density = clamp(frame.effectParams.y, 1.0, 96.0);
    float spacing = clamp(frame.effectParams.w, 0.1, 8.0);
    vec2 objectPixels = max(abs(frame.effectDomain.zw) *
                                frame.outputSizeAndInverse.xy,
                            vec2(1.0));
    float pixelRepeatLimit = max(2.0, min(objectPixels.x, objectPixels.y));
    float densityLimit = max(2.0, density * density * 1.5);
    float maxRepeat = clamp(max(pixelRepeatLimit, densityLimit),
                            2.0,
                            2048.0);
    float continuousZoom = max(frame.effectParams.x, 0.0);
    float zoomPhase = fract(continuousZoom);
    float motionPhase = frame.effectParams.z * 0.012;
    float shapedPhase = perceptualRecursiveTileZoomPhase(zoomPhase);
    float childScale = exp2(log2(maxRepeat) * shapedPhase);
    float parentScale = maxRepeat;
    vec2 drift = vec2(motionPhase * 0.13 * spacing,
                      motionPhase * 0.07 * spacing);
    vec2 exactDomainUv = fract(domainUv);
    vec2 childDomainUv = fract((domainUv - vec2(0.5)) * childScale +
                               vec2(0.5) + drift);
    vec2 parentDomainUv = fract((domainUv - vec2(0.5)) * parentScale +
                                vec2(0.5) + drift);
    vec2 exactSourceUv = generatedEffectDomainSourceUv(exactDomainUv);
    vec2 childSourceUv = generatedEffectDomainSourceUv(childDomainUv);
    vec2 parentSourceUv = generatedEffectDomainSourceUv(parentDomainUv);
    vec4 exact = texture(u_texture, textureInteriorClamp(exactSourceUv));
    vec4 child = texture(u_texture, textureInteriorClamp(childSourceUv));
    vec4 parent = texture(u_texture, textureInteriorClamp(parentSourceUv));
    if (generatedEffectAppliesMaskMatte()) {
        exact.a *= treatedMaskValue(textureInteriorClamp(
            generatedEffectMaskDomainUv(exactDomainUv)));
        child.a *= treatedMaskValue(textureInteriorClamp(
            generatedEffectMaskDomainUv(childDomainUv)));
        parent.a *= treatedMaskValue(textureInteriorClamp(
            generatedEffectMaskDomainUv(parentDomainUv)));
    }
    float replace = smoothstep(0.36, 0.92, zoomPhase);
    vec4 recursive = mix(child, parent, replace);
    return mix(recursive, exact, periodicOriginalWeight(continuousZoom));
}

vec4 recursiveZoomVariantSample(vec2 uv, int mode) {
    if (mode == 30) {
        return objectRecursiveZoomTileSample(uv);
    }

    vec2 domainUv = generatedEffectDomainUv(uv);
    float density = clamp(frame.effectParams.y, 1.0, 96.0);
    float spacing = clamp(frame.effectParams.w, 0.1, 8.0);
    // One complete phase moves from the current scale into the next tiled
    // scale.  Zoom phase comes from the effect zoom parameter, not transport
    // playback or preview/timeline zoom.  Integer effect zoom positions are
    // exact original-frame anchors for every recursive zoom variant, so
    // keyframed zooms are continuous and periodically resolve back to source.
    float recursionBase = clamp(1.65 + density * 0.025 + spacing * 0.22,
                                2.0,
                                6.0);
    float continuousZoom = max(frame.effectParams.x, 0.0);
    float zoomPhase = fract(continuousZoom);
    float motionPhase = frame.effectParams.z * 0.012;
    float childScale = pow(recursionBase, zoomPhase);
    bool exactTileMode = mode == 30;
    // Tile recursion must never crossfade through a scale below one source
    // domain.  A below-one layer stretches the masked subject.  Instead, tile
    // mode blends upward from the current exact bounding-box repeat to the
    // next repeat density, so a tile scale of one samples the full box exactly
    // and higher densities are seamless repeats of that same box.
    float tileLayerScale = exactTileMode
        ? childScale * recursionBase
        : childScale / recursionBase;
    vec2 childDomainUv =
        recursiveZoomVariantUv(domainUv, childScale, continuousZoom, motionPhase, mode);
    vec2 parentDomainUv =
        recursiveZoomVariantUv(domainUv, tileLayerScale, continuousZoom - 1.0, motionPhase, mode);
    vec2 childUv = generatedEffectDomainSourceUv(childDomainUv);
    vec2 parentUv = generatedEffectDomainSourceUv(parentDomainUv);
    vec4 child = texture(u_texture, textureInteriorClamp(childUv));
    vec4 parent = texture(u_texture, textureInteriorClamp(parentUv));
    if (generatedEffectAppliesMaskMatte()) {
        child.a *= treatedMaskValue(textureInteriorClamp(
            generatedEffectMaskDomainUv(childDomainUv)));
        parent.a *= treatedMaskValue(textureInteriorClamp(
            generatedEffectMaskDomainUv(parentDomainUv)));
    }
    float replace = smoothstep(0.36, 0.92, zoomPhase);
    vec4 recursive = mix(child, parent, replace);
    vec4 original = texture(
        u_texture,
        textureInteriorClamp(generatedEffectDomainSourceUv(domainUv)));
    if (generatedEffectAppliesMaskMatte()) {
        original.a *= treatedMaskValue(
            textureInteriorClamp(generatedEffectMaskDomainUv(domainUv)));
    }
    return mix(recursive, original, periodicOriginalWeight(continuousZoom));
}

vec4 recursiveZoomTileSample(vec2 uv) {
    return recursiveZoomVariantSample(uv, 30);
}

vec2 smoothEdgeBezierPoint(float t) {
    vec2 p0 = frame.effectDomain.xy;
    vec2 p1 = frame.effectDomain.zw;
    vec2 p2 = frame.effectMaskDomain.xy;
    vec2 p3 = frame.effectMaskDomain.zw;
    float u = 1.0 - t;
    return p0 * (u * u * u) +
           p1 * (3.0 * u * u * t) +
           p2 * (3.0 * u * t * t) +
           p3 * (t * t * t);
}

float smoothEdgeCurveYAtX(float x) {
    float bestDistance = 99.0;
    float bestY = 0.5;
    for (int i = 0; i <= 32; ++i) {
        float t = float(i) / 32.0;
        vec2 p = smoothEdgeBezierPoint(t);
        float d = abs(p.x - x);
        if (d < bestDistance) {
            bestDistance = d;
            bestY = p.y;
        }
    }
    return clamp(bestY, 0.0, 1.0);
}

vec4 smoothEdgeSample(vec2 uv, float edgeMode) {
    float widthPixels = clamp(frame.effectParams.y, 1.0, 200.0);
    float fade = clamp(frame.effectParams.x / 8.0, 0.0, 1.0);
    float stretch = clamp(frame.effectParams.z / 8.0, 0.0, 1.0);

    float outsideDistancePixels = uv.x * widthPixels;
    if (edgeMode == 44.0) {
        outsideDistancePixels = (1.0 - uv.x) * widthPixels;
    } else if (edgeMode == 45.0) {
        outsideDistancePixels = uv.x * widthPixels;
    } else if (edgeMode == 46.0) {
        outsideDistancePixels = (1.0 - uv.y) * widthPixels;
    } else if (edgeMode == 47.0) {
        outsideDistancePixels = uv.y * widthPixels;
    }
    float normalizedDistance = clamp(outsideDistancePixels / widthPixels, 0.0, 1.0);
    float easedDistance = mix(
        normalizedDistance,
        smoothstep(0.0, 1.0, normalizedDistance),
        fade);
    float edgeHold = clamp(mix(0.0, 0.00075, stretch) * easedDistance,
                           0.0,
                           0.002);

    vec2 sampleUv = uv;
    if (edgeMode == 44.0) {
        sampleUv = vec2(edgeHold, uv.y);
    } else if (edgeMode == 45.0) {
        sampleUv = vec2(1.0 - edgeHold, uv.y);
    } else if (edgeMode == 46.0) {
        sampleUv = vec2(uv.x, edgeHold);
    } else if (edgeMode == 47.0) {
        sampleUv = vec2(uv.x, 1.0 - edgeHold);
    }
    return texture(u_texture, textureInteriorClamp(sampleUv));
}

void main() {
    bool tileFill = pc.u_highlights.a < -6.5;
    bool progressiveBidirectionalEdgeStretchFill =
        pc.u_highlights.a < -5.5 && !tileFill;
    bool mirrorFill = pc.u_highlights.a < -3.5 &&
        !progressiveBidirectionalEdgeStretchFill &&
        !tileFill;
    bool progressiveEdgeStretchFill = pc.u_highlights.a < -2.5 &&
        !mirrorFill &&
        !tileFill;
    bool edgeStretchFill = pc.u_highlights.a < -1.5 &&
        !progressiveEdgeStretchFill &&
        !mirrorFill &&
        !tileFill;
    bool blurredFill = pc.u_highlights.a < -0.5 &&
        !edgeStretchFill &&
        !progressiveEdgeStretchFill &&
        !mirrorFill &&
        !tileFill;
    bool backgroundFill = mirrorFill ||
        progressiveEdgeStretchFill ||
        progressiveBidirectionalEdgeStretchFill ||
        tileFill ||
        edgeStretchFill ||
        blurredFill;
    bool earlyMaskOverlay = !backgroundFill &&
        pc.u_shadows.a > 1.5 && pc.u_shadows.a < 2.5;
    bool earlyMaskOnly = !backgroundFill &&
        pc.u_shadows.a > 2.5 && pc.u_shadows.a < 3.5;
    float resolvedMaskValue = 1.0;
    if (earlyMaskOverlay || earlyMaskOnly) {
        vec2 maskUv = v_texCoord;
        resolvedMaskValue = treatedMaskValue(maskUv);
        if (resolvedMaskValue <= 0.0) {
            discard;
        }
        // A mask-only pass does not depend on the source image or its grade.
        // Return before paying for either on every covered fragment.
        if (earlyMaskOnly) {
            outColor = vec4(vec3(resolvedMaskValue),
                            resolvedMaskValue * pc.u_opacity);
            return;
        }
    }
    // Background fills repurpose u_shadows.a for the signed
    // output-height/source-height mapping. It is geometry, not an effect mode.
    // Without this namespace boundary, ordinary zoom ratios such as 4, 5, or
    // 6 accidentally select Synth 3D, Difference Matte, or Mirror Ring.
    bool mirrorRing = !backgroundFill &&
        pc.u_shadows.a > 5.5 && pc.u_shadows.a < 6.5;
    bool tessellation = !backgroundFill &&
        pc.u_shadows.a > 6.5 && pc.u_shadows.a < 7.5;
    int artisticMode = backgroundFill
        ? 0
        : int(floor(pc.u_shadows.a + 0.5));
    vec2 effectUv = v_texCoord;
    if (mirrorRing) {
        vec2 p = v_texCoord - vec2(0.5);
        float radius = length(p) * 2.0;
        float grain = clamp(frame.effectParams.x, 0.1, 8.0);
        float sectors = clamp(floor(frame.effectParams.y + 0.5), 2.0, 96.0);
        float geometry = clamp(frame.effectParams.w, 0.1, 8.0);
        float angle = atan(p.y, p.x) + frame.effectParams.z * 0.01;
        float wedge = 6.28318530718 / sectors;
        angle = abs(mod(angle + wedge * 0.5, wedge) - wedge * 0.5);
        float radial = mirroredCoord(radius * geometry / grain);
        effectUv = vec2(0.5) + vec2(cos(angle), sin(angle)) * radial * 0.5;
    } else if (tessellation) {
        float grain = clamp(frame.effectParams.x, 0.1, 8.0);
        float cells = clamp(floor(frame.effectParams.y + 0.5), 1.0, 96.0);
        float geometry = clamp(frame.effectParams.w, 0.1, 8.0);
        float tileScale = cells / grain;
        vec2 tile = v_texCoord * tileScale;
        vec2 cell = floor(tile);
        vec2 local = fract(tile);
        if (mod(cell.x + cell.y, 2.0) > 0.5) local.x = 1.0 - local.x;
        if (local.x + local.y > 1.0) local = vec2(1.0) - local.yx;
        effectUv = vec2(local.x + 0.5 * local.y * geometry,
                        0.86602540378 * local.y / geometry);
    } else if (artisticMode == 8) { // Kaleidoscope
        vec2 p = v_texCoord - 0.5;
        float grain = clamp(frame.effectParams.x, 0.1, 8.0);
        float sectors = clamp(floor(frame.effectParams.y + 0.5), 2.0, 96.0);
        float geometry = clamp(frame.effectParams.w, 0.1, 8.0);
        float r = length(p) * geometry / grain;
        float wedge = 6.28318530718 / sectors;
        float inputAngle = atan(p.y, p.x) + frame.effectParams.z * 0.01;
        float a = abs(mod(inputAngle + wedge * 0.5, wedge) - wedge * 0.5);
        effectUv = 0.5 + vec2(cos(a), sin(a)) * r;
    } else if (artisticMode == 9) { // Hexagonal prism
        float grain = clamp(frame.effectParams.x, 0.1, 8.0);
        float cells = clamp(floor(frame.effectParams.y + 0.5), 1.0, 96.0);
        float geometry = clamp(frame.effectParams.w, 0.1, 8.0);
        float phase = frame.effectParams.z * 0.01;
        mat2 rotation = mat2(cos(phase), -sin(phase), sin(phase), cos(phase));
        vec2 p = rotation * (v_texCoord - 0.5) * (cells / grain) + 0.5;
        vec2 q = vec2(p.x - p.y * 0.5, p.y * 0.8660254);
        vec2 h = abs(fract(q) - 0.5);
        effectUv = 0.5 + vec2(h.x + h.y * 0.5 * geometry,
                              h.y / geometry) * 0.85;
    } else if (artisticMode == 10) { // Droste recursion
        vec2 p = v_texCoord - 0.5;
        float r = max(length(p), 0.0001);
        float grain = clamp(frame.effectParams.x, 0.1, 8.0);
        float density = clamp(frame.effectParams.y, 1.0, 96.0);
        float spacing = clamp(frame.effectParams.w, 0.1, 8.0);
        float recursionBase = clamp(1.15 + density * 0.035, 1.2, 4.5);
        float a = atan(p.y, p.x) + log(r) * spacing +
                  frame.effectParams.z * 0.01;
        float rr = exp(fract(log(r) / log(recursionBase)) *
                       log(recursionBase)) * (0.24 * grain);
        effectUv = 0.5 + vec2(cos(a), sin(a)) * rr;
    } else if (artisticMode >= 30 && artisticMode <= 36) { // Recursive zoom variants
        effectUv = v_texCoord;
    } else if (artisticMode == 11) { // Polar tunnel
        vec2 p = v_texCoord - 0.5;
        effectUv = vec2(fract(atan(p.y, p.x) / 6.2831853 + 0.5), fract(0.16 / max(length(p), 0.025)));
    } else if (artisticMode == 12) { // Tiny planet
        vec2 p = v_texCoord - 0.5;
        effectUv = vec2(fract(atan(p.y, p.x) / 6.2831853 + 0.5), clamp(1.15 - length(p) * 1.75, 0.0, 1.0));
    } else if (artisticMode == 13) { // Infinite mirror
        vec2 p = v_texCoord - 0.5;
        float grain = clamp(frame.effectParams.x, 0.1, 8.0);
        float density = clamp(frame.effectParams.y, 1.0, 96.0);
        float spacing = clamp(frame.effectParams.w, 0.1, 8.0);
        float phase = frame.effectParams.z * 0.01;
        mat2 rotation = mat2(cos(phase), -sin(phase), sin(phase), cos(phase));
        vec2 rp = rotation * p;
        float recursionBase = clamp(1.15 + density * 0.035, 1.2, 4.5);
        float band = fract(-log(max(max(abs(rp.x), abs(rp.y)), 0.001)) /
                           log(recursionBase) * spacing);
        effectUv = 0.5 + normalize(rp + vec2(0.0001)) *
                            band * clamp(0.48 * grain, 0.05, 1.5);
    } else if (artisticMode == 14) { // Quad mirror
        float grain = clamp(frame.effectParams.x, 0.1, 8.0);
        float cells = clamp(floor(frame.effectParams.y + 0.5), 1.0, 96.0);
        float geometry = clamp(frame.effectParams.w, 0.1, 8.0);
        float phase = frame.effectParams.z * 0.01;
        mat2 rotation = mat2(cos(phase), -sin(phase), sin(phase), cos(phase));
        vec2 tiled = rotation * (v_texCoord - 0.5) * (cells / grain);
        vec2 local = vec2(mirroredCoord(tiled.x),
                          mirroredCoord(tiled.y));
        effectUv = 0.5 + abs(local - 0.5) * geometry;
    } else if (artisticMode == 15) { // Slit scan
        float band = floor(v_texCoord.y * 96.0);
        effectUv.x = mirroredCoord(v_texCoord.x + sin(band * 0.37) * 0.22);
    } else if (artisticMode == 16) { // Procedural displacement map
        vec2 wave = vec2(sin(v_texCoord.y * 31.0), cos(v_texCoord.x * 27.0)) * 0.025;
        effectUv = v_texCoord + wave;
    } else if (artisticMode == 17) { // Twirl / vortex
        vec2 p = v_texCoord - 0.5;
        float a = atan(p.y, p.x) + (1.0 - smoothstep(0.0, 0.72, length(p))) * 5.0;
        effectUv = 0.5 + vec2(cos(a), sin(a)) * length(p);
    } else if (artisticMode == 18) { // Ripple / shockwave
        vec2 p = v_texCoord - 0.5;
        effectUv = v_texCoord + normalize(p + vec2(0.0001)) * sin(length(p) * 70.0) * 0.018;
    } else if (artisticMode == 19) { // Pixel sorting
        float column = floor(v_texCoord.x * 160.0);
        effectUv.y = fract(v_texCoord.y + fract(sin(column * 91.73) * 43758.5) * 0.45);
    } else if (artisticMode == 20) { // Datamosh / glitch blocks
        vec2 block = floor(v_texCoord * vec2(24.0, 14.0));
        float hash = fract(sin(dot(block, vec2(12.9898, 78.233))) * 43758.5453);
        effectUv.x = mirroredCoord(v_texCoord.x + step(0.68, hash) * (hash - 0.5) * 0.35);
    } else if (artisticMode == 22) { // Halftone mosaic sampling
        effectUv = (floor(v_texCoord * 120.0) + 0.5) / 120.0;
    } else if (artisticMode == 23) { // Glass / refraction
        vec2 cell = floor(v_texCoord * 18.0);
        vec2 local = fract(v_texCoord * 18.0) - 0.5;
        float hash = fract(sin(dot(cell, vec2(41.7, 289.1))) * 43758.5);
        effectUv = v_texCoord + normalize(local + vec2(0.001)) * (hash - 0.5) * 0.035;
    } else if (artisticMode >= 39 && artisticMode <= 43) { // Source mosaic variants
        float density = clamp(frame.effectParams.w, 1.0, 96.0);
        effectUv = generatedEffectDomainSourceUv(
            sourceMosaicMicroUv(generatedEffectDomainUv(v_texCoord),
                                artisticMode,
                                density,
                                frame.effectParams.y + frame.effectParams.z));
    } else if (artisticMode >= 44 && artisticMode <= 47) { // Smooth Edge fringe
        effectUv = v_texCoord;
    }
    bool recursiveZoomVariant = !backgroundFill &&
        artisticMode >= 30 && artisticMode <= 36;
    vec4 c = tileFill
        ? tileFillSample(v_texCoord)
        : progressiveBidirectionalEdgeStretchFill
        ? progressiveBidirectionalEdgeStretchSample(v_texCoord)
        : mirrorFill
        ? mirrorFillSample(v_texCoord)
        : (progressiveEdgeStretchFill || edgeStretchFill
            ? edgeStretchFillSample(v_texCoord)
            : (blurredFill ? blurredFillSample(v_texCoord) : texture(u_texture, textureInteriorClamp(effectUv))));
    if (recursiveZoomVariant) {
        c = recursiveZoomVariantSample(v_texCoord, artisticMode);
    } else if (artisticMode >= 44 && artisticMode <= 47) {
        c = smoothEdgeSample(v_texCoord, artisticMode);
    }

    float sourceAlpha = c.a;
    vec3 rgb = c.rgb;
    if (generatedEffectAppliesMaskMatte() &&
        ((artisticMode >= 38 && artisticMode <= 43))) {
        sourceAlpha *= treatedMaskValue(textureInteriorClamp(effectUv));
    }
    if (artisticMode == 24 || artisticMode == 25) {
        float sampleRadius = clamp(frame.effectParams.y, 1.0, 4.0);
        vec2 texel = sampleRadius / vec2(textureSize(u_texture, 0));
        float tl = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2(-1.0, -1.0))).rgb);
        float tc = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2( 0.0, -1.0))).rgb);
        float tr = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2( 1.0, -1.0))).rgb);
        float ml = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2(-1.0,  0.0))).rgb);
        float mr = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2( 1.0,  0.0))).rgb);
        float bl = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2(-1.0,  1.0))).rgb);
        float bc = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2( 0.0,  1.0))).rgb);
        float br = lumaOf(texture(u_texture, textureInteriorClamp(v_texCoord + texel * vec2( 1.0,  1.0))).rgb);
        float gx = -tl - 2.0 * ml - bl + tr + 2.0 * mr + br;
        float gy = -tl - 2.0 * tc - tr + bl + 2.0 * bc + br;
        float edge = clamp(length(vec2(gx, gy)) * max(0.1, frame.effectParams.x), 0.0, 1.0);
        if (artisticMode == 24) {
            rgb = vec3(edge);
        } else {
            vec3 neon = 0.5 + 0.5 * cos(vec3(0.0, 2.1, 4.2) + edge * 8.0 + frame.effectParams.z * 0.03);
            rgb = clamp(rgb * 0.18 + neon * edge * max(0.1, frame.effectParams.x), 0.0, 1.0);
        }
    } else if (artisticMode == 37) {
        rgb = hueShiftRgb(rgb, frame.effectParams.x);
    } else if (artisticMode == 38) {
        vec2 screenUv = gl_FragCoord.xy * frame.outputSizeAndInverse.zw;
        screenUv.y = 1.0 - screenUv.y;
        float guideScale = clamp(frame.effectParams.x, 0.5, 8.0);
        vec2 guideUv = textureInteriorClamp((screenUv - vec2(0.5)) / guideScale + vec2(0.5));
        vec3 guide = texture(u_texture, guideUv).rgb;
        float tileLum = max(lumaOf(rgb), 0.01);
        float guideLum = max(lumaOf(guide), 0.01);
        float lumaMatch = clamp(frame.effectParams.y, 0.0, 1.0);
        float hueMatch = clamp(frame.effectParams.z, 0.0, 1.0);
        vec3 lumaAdapted = rgb * clamp(guideLum / tileLum, 0.25, 4.0);
        vec3 guideChroma = guide / guideLum;
        vec3 hueAdapted = guideChroma * max(lumaOf(lumaAdapted), 0.01);
        rgb = clamp(mix(rgb, mix(lumaAdapted, hueAdapted, hueMatch), lumaMatch),
                    vec3(0.0),
                    vec3(1.0));
    } else if (artisticMode >= 39 && artisticMode <= 43) {
        float guideScale = clamp(frame.effectParams.x, 0.5, 8.0);
        vec2 domainUv = generatedEffectDomainUv(v_texCoord);
        vec2 guideUv = textureInteriorClamp(
            generatedEffectDomainSourceUv((domainUv - vec2(0.5)) / guideScale + vec2(0.5)));
        vec3 guide = texture(u_texture, guideUv).rgb;
        rgb = adaptToMosaicGuide(rgb,
                                 guide,
                                 clamp(frame.effectParams.y, 0.0, 1.0),
                                 clamp(frame.effectParams.z, 0.0, 1.0));
    } else if (artisticMode >= 26 && artisticMode <= 28) {
        vec2 texel = 1.0 / vec2(textureSize(u_mask, 0));
        float centerMask = texture(u_mask, v_texCoord).r;
        float nearest = 99.0;
        for (int y = -8; y <= 8; ++y) {
            for (int x = -8; x <= 8; ++x) {
                float sampleMask = texture(u_mask, textureInteriorClamp(v_texCoord + vec2(x, y) * texel)).r;
                if (sampleMask > 0.5) nearest = min(nearest, length(vec2(x, y)));
            }
        }
        float radius = clamp(frame.effectParams.y, 1.0, 8.0);
        float dilation = 1.0 - smoothstep(radius - 1.0, radius, nearest);
        float outline = dilation * (1.0 - centerMask);
        int colorIndex = 0;
        float cycle = frame.effectParams.z * 0.04;
        float spacing = max(1.0, frame.effectParams.w * 8.0);
        if (artisticMode == 26) colorIndex = int(mod(floor(gl_FragCoord.x / spacing + cycle), 3.0));
        if (artisticMode == 27) colorIndex = int(mod(floor((gl_FragCoord.x + gl_FragCoord.y) / spacing + cycle), 3.0));
        if (artisticMode == 28) colorIndex = int(mod(floor(nearest / max(1.0, spacing * 0.25) + cycle), 3.0));
        vec3 paletteColor = colorIndex == 0 ? pc.u_shadows.rgb
                           : (colorIndex == 1 ? pc.u_midtones.rgb : pc.u_highlights.rgb);
        float dilationOpacity = clamp(frame.effectParams.x, 0.0, 1.0);
        rgb = mix(rgb, paletteColor, outline * dilationOpacity);
        sourceAlpha = max(sourceAlpha, outline * dilationOpacity);
    }
    if (artisticMode == 21) { // RGB split / chromatic aberration
        vec2 radial = (v_texCoord - 0.5) * 0.035;
        rgb.r = texture(u_texture, textureInteriorClamp(v_texCoord + radial)).r;
        rgb.b = texture(u_texture, textureInteriorClamp(v_texCoord - radial)).b;
    } else if (artisticMode == 22) {
        float lum = lumaOf(rgb);
        vec2 dotUv = fract(v_texCoord * 120.0) - 0.5;
        float ink = 1.0 - smoothstep(sqrt(max(lum, 0.0)) * 0.48,
                                     sqrt(max(lum, 0.0)) * 0.48 + 0.08,
                                     length(dotUv));
        rgb = vec3(ink);
    }
    // Some hardware-direct decoder paths provide valid color but undefined/zero alpha.
    // Treat non-black, near-zero-alpha texels as opaque to avoid black preview frames.
    if (sourceAlpha <= 0.0001 && !generatedEffectAppliesMaskMatte()) {
        if (max(max(rgb.r, rgb.g), rgb.b) > 0.0001) {
            sourceAlpha = 1.0;
        } else {
            rgb = vec3(0.0);
        }
    } else if (sourceAlpha <= 0.0001) {
        rgb = vec3(0.0);
    }

    if (pc.u_midtones.a > 0.0 && sourceAlpha > 0.0) {
        vec2 texelSize = 1.0 / vec2(textureSize(u_texture, 0));
        float alphaSum = 0.0;
        int sampleCount = 0;
        int radius = int(ceil(pc.u_midtones.a));
        for (int dy = -radius; dy <= radius; dy++) {
            for (int dx = -radius; dx <= radius; dx++) {
                vec2 offset = vec2(float(dx), float(dy)) * texelSize;
                vec2 sampleCoord = textureInteriorClamp(v_texCoord + offset);
                alphaSum += texture(u_texture, sampleCoord).a;
                sampleCount++;
            }
        }
        float blurredAlpha = alphaSum / float(sampleCount);
        sourceAlpha = pow(blurredAlpha, 1.0 / max(0.01, pc.u_highlights.a));
    }

    bool synth3d = !backgroundFill &&
        pc.u_shadows.a > 3.5 && pc.u_shadows.a < 4.5;
    bool differenceMatte = !backgroundFill &&
        pc.u_shadows.a > 4.5 && pc.u_shadows.a < 5.5;
    if (differenceMatte) {
        vec3 referenceRgb = texture(u_mask, v_texCoord).rgb;
        float difference = max(max(abs(rgb.r - referenceRgb.r),
                                   abs(rgb.g - referenceRgb.g)),
                               abs(rgb.b - referenceRgb.b));
        float threshold = clamp(pc.u_midtones.a, 0.0, 1.0);
        float softness = max(0.00001, clamp(pc.u_highlights.a, 0.0, 1.0));
        float matte = smoothstep(threshold - softness, threshold + softness, difference);
        outColor = vec4(vec3(matte), pc.u_opacity);
        return;
    }

    if (!backgroundFill) {
        float luminance = lumaOf(rgb);
        float shadowWeight = pow(1.0 - luminance, 2.0);
        float midtoneWeight = 1.0 - abs(luminance - 0.5) * 2.0;
        float highlightWeight = pow(luminance, 2.0);

        rgb *= (1.0 + pc.u_shadows.rgb * shadowWeight);
        vec3 midtoneAdjust = pc.u_midtones.rgb * midtoneWeight;
        rgb.r = pow(max(rgb.r, 0.0), 1.0 / max(0.0001, 1.0 + midtoneAdjust.r));
        rgb.g = pow(max(rgb.g, 0.0), 1.0 / max(0.0001, 1.0 + midtoneAdjust.g));
        rgb.b = pow(max(rgb.b, 0.0), 1.0 / max(0.0001, 1.0 + midtoneAdjust.b));
        rgb += pc.u_highlights.rgb * highlightWeight;

        bool maskOverlay = pc.u_shadows.a > 1.5 && pc.u_shadows.a < 2.5;
        bool maskOnly = pc.u_shadows.a > 2.5 && pc.u_shadows.a < 3.5;
        bool maskCurveEnabled = maskOverlay && pc.u_midtones.a < -0.5;
        bool curveEnabled = (pc.u_shadows.a > 0.5 && pc.u_shadows.a < 1.5) ||
                            maskCurveEnabled;
        if (curveEnabled) {
            rgb = applyCurveLut(rgb, maskCurveEnabled);
        }

        if (synth3d) {
            vec2 centered = v_texCoord - vec2(0.5);
            float radius = length(centered);
            float scan = 0.94 + 0.06 * sin(v_texCoord.y * 96.0);
            vec3 synthTone = vec3(0.88 + v_texCoord.x * 0.18,
                                  0.96,
                                  1.08 - v_texCoord.y * 0.20);
            rgb = clamp(rgb * synthTone * scan, vec3(0.0), vec3(1.0));
            rgb += vec3(0.035, 0.012, 0.055) * smoothstep(0.18, 0.72, radius);
            sourceAlpha *= 1.0 - smoothstep(0.50, 0.74, radius) * 0.34;
        }
    }

    rgb = ((rgb - 0.5) * pc.u_contrast) + 0.5 + vec3(pc.u_brightness);
    float luma = lumaOf(rgb);
    rgb = mix(vec3(luma), rgb, pc.u_saturation);
    rgb = clamp(rgb, vec3(0.0), vec3(1.0));

    bool maskShadow = !backgroundFill && pc.u_shadows.a > 28.5 && pc.u_shadows.a < 29.5;
    if (maskShadow) {
        float shadowAlpha = softMaskShadow(v_texCoord, pc.u_midtones.a) * pc.u_opacity;
        outColor = vec4(0.0, 0.0, 0.0, clamp(shadowAlpha, 0.0, 1.0));
        return;
    }

    bool maskOverlay = !backgroundFill && earlyMaskOverlay;
    bool maskOnly = !backgroundFill && earlyMaskOnly;
    if (maskOverlay || maskOnly) {
        float edgeGray = maskEdgeWeight(resolvedMaskValue);
        if (edgeGray > 0.0) {
            rgb = mix(rgb, vec3(lumaOf(rgb)), edgeGray);
        }
        sourceAlpha *= resolvedMaskValue;
    }

    c.a = clamp(sourceAlpha * pc.u_opacity, 0.0, 1.0);
    c.rgb = rgb * c.a;
    outColor = c;
}
