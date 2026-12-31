// Shows a picture pixel by pixel, in no order, with an edge that glows.
uniform float shown = 1.0; // from nothing at 0 to all of it at 1
uniform vec3 glow = vec3(0.4, 0.9, 1.0);

float chance(vec2 cell) {
    return fract(sin(dot(cell, vec2(12.9898, 78.233))) * 43758.5453);
}

vec4 shade() {
    vec4 picture = texture(image, uv) * tint;
    float left = shown * 1.25 - chance(floor(uv * imageSize)); // since this pixel came
    picture.rgb = mix(glow, picture.rgb, clamp(left * 4.0, 0.0, 1.0));
    picture.a *= step(0.0, left);
    return picture;
}
