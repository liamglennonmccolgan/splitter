// A band of light that passes over a picture every few seconds.
uniform float every = 2.5;     // seconds
uniform float width = 0.18;    // of the picture
uniform vec3 color = vec3(1.0, 1.0, 0.85);

vec4 shade() {
    vec4 picture = texture(image, uv) * tint;
    vec2 place = (uv - region.xy) / region.zw; // 0 to 1 over the part of the image that is shown
    float band = fract(time / every) * 4.0;    // out of sight most of the time
    float away = abs(place.x + place.y * 0.5 - band);
    picture.rgb = mix(picture.rgb, color, 0.8 * smoothstep(width, 0.0, away));
    return picture;
}
