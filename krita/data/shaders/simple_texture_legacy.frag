/*
 *  shader for handling scaling
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

uniform sampler2D texture0;

varying mediump vec4 v_textureCoordinate;

// view-only black and white preview
uniform int krGrayscale;

void main() {
    vec4 col = texture2D(texture0, v_textureCoordinate.st);


#ifdef USE_OCIO
    gl_FragColor = OCIODisplay(col);
#else /* USE_OCIO */
    gl_FragColor = col;
#endif /* USE_OCIO */
    if (krGrayscale != 0) {
        gl_FragColor.rgb = vec3(dot(gl_FragColor.rgb, vec3(0.299, 0.587, 0.114)));
    }
}
