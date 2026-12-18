// The recording's HUD overlay track on the GPU (hud/osd_overlay.cpp): a layer
// image (begin_layer's) read back, and two compared in tiles, so the capture
// reads back only what changed. GLES 2: no pixel buffer objects, so a read is
// synchronous - which is why it is kept to the tiles that differ.
#include <cstdio>
#include <cstring>

#include "render/canvas_gles.hpp"

namespace render {

bool CanvasGles::read_layer(ImageId image, int x, int y, int w, int h, uint8_t* rgba) {
    const auto it = layer_size_.find(image);
    if (it == layer_size_.end() || !layer_fbo_ || w <= 0 || h <= 0) return false;
    const int iw = it->second.first, ih = it->second.second;
    if (x < 0 || y < 0 || x + w > iw || y + h > ih) return false;
    GLint was = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was);
    glBindFramebuffer(GL_FRAMEBUFFER, layer_fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        // GL's rows are from the bottom: the image's row y from the top is
        // its row ih - 1 - y.
        glReadPixels(x, ih - y - h, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        ok = glGetError() == GL_NO_ERROR;
        const size_t row = (size_t)w * 4;
        std::vector<uint8_t> t(row);
        for (int r = 0; r < h / 2; r++) {
            uint8_t* a = rgba + r * row;
            uint8_t* b = rgba + (size_t)(h - 1 - r) * row;
            memcpy(t.data(), a, row); memcpy(a, b, row); memcpy(b, t.data(), row);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was);
    return ok;
}

namespace {
const char* kTilesVert =
    "attribute vec2 pos;\n"
    "void main() { gl_Position = vec4(pos, 0.0, 1.0); }\n";
// One fragment per tile: its 16 x 16 pixels of both images, exactly (the
// images are sampled at their texels' centres, nearest). The tiles start at
// the image's top left, as the screen's rows are counted - GL's rows start at
// its bottom, and a height that is not a multiple of 16 would shift them.
const char* kTilesFrag =
    "precision highp float;\n"
    "uniform sampler2D now_tex;\n"
    "uniform sampler2D before_tex;\n"
    "uniform vec2 size;\n"
    "uniform float rows;\n"
    "uniform float have_before;\n"
    "void main() {\n"
    "    float tx = floor(gl_FragCoord.x), ty = rows - 1.0 - floor(gl_FragCoord.y);\n"
    "    float changed = 1.0 - have_before, used = 0.0;\n"
    "    for (int j = 0; j < 16; j++) {\n"
    "        for (int i = 0; i < 16; i++) {\n"
    "            vec2 uv = vec2((tx * 16.0 + float(i) + 0.5) / size.x,\n"
    "                           (size.y - (ty * 16.0 + float(j)) - 0.5) / size.y);\n"
    "            vec4 a = texture2D(now_tex, uv);\n"
    "            vec4 b = texture2D(before_tex, uv);\n"
    "            if (max(max(a.r, a.g), max(a.b, a.a)) > 0.0) used = 1.0;\n"
    "            if (any(notEqual(a, b))) changed = 1.0;\n"
    "        }\n"
    "    }\n"
    "    gl_FragColor = vec4(changed, used, 0.0, 1.0);\n"
    "}\n";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {0};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        fprintf(stderr, "overlay tiles shader: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

void nearest(GLuint tex, bool on) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, on ? GL_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, on ? GL_NEAREST : GL_LINEAR);
}
}  // namespace

bool CanvasGles::layer_tiles(ImageId now, ImageId before, int w, int h, std::vector<uint8_t>& tiles) {
    if (tiles_failed_ || !now || w <= 0 || h <= 0) return false;
    if (!tiles_program_) {
        GLuint vs = compile(GL_VERTEX_SHADER, kTilesVert), fs = compile(GL_FRAGMENT_SHADER, kTilesFrag);
        if (!vs || !fs) { tiles_failed_ = true; return false; }
        tiles_program_ = glCreateProgram();
        glAttachShader(tiles_program_, vs);
        glAttachShader(tiles_program_, fs);
        glBindAttribLocation(tiles_program_, 0, "pos");
        glLinkProgram(tiles_program_);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = 0;
        glGetProgramiv(tiles_program_, GL_LINK_STATUS, &ok);
        if (!ok) { tiles_failed_ = true; return false; }
    }
    const int tw = (w + kLayerTile - 1) / kLayerTile, th = (h + kLayerTile - 1) / kLayerTile;
    if (!tiles_fbo_) glGenFramebuffers(1, &tiles_fbo_);
    if (!tiles_tex_) glGenTextures(1, &tiles_tex_);
    glActiveTexture(GL_TEXTURE0);
    if (tw != tiles_w_ || th != tiles_h_) {
        glBindTexture(GL_TEXTURE_2D, tiles_tex_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        tiles_w_ = tw; tiles_h_ = th;
    }
    GLint was_fb = 0, vp[4];
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was_fb);
    glGetIntegerv(GL_VIEWPORT, vp);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST), blend = glIsEnabled(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, tiles_fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tiles_tex_, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
        glViewport(0, 0, tw, th);
        glUseProgram(tiles_program_);
        glActiveTexture(GL_TEXTURE0);
        nearest(now, true);
        glActiveTexture(GL_TEXTURE1);
        nearest(before ? before : now, true);
        glUniform1i(glGetUniformLocation(tiles_program_, "now_tex"), 0);
        glUniform1i(glGetUniformLocation(tiles_program_, "before_tex"), 1);
        glUniform2f(glGetUniformLocation(tiles_program_, "size"), (float)w, (float)h);
        glUniform1f(glGetUniformLocation(tiles_program_, "rows"), (float)th);
        glUniform1f(glGetUniformLocation(tiles_program_, "have_before"), before ? 1.0f : 0.0f);
        static const float quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        std::vector<uint8_t> px((size_t)tw * th * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, tw, th, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        ok = glGetError() == GL_NO_ERROR;
        tiles.assign((size_t)tw * th, 0);
        for (int r = 0; r < th; r++)       // rows of tiles from the top
            for (int c = 0; c < tw; c++) {
                const uint8_t* p = &px[((size_t)(th - 1 - r) * tw + c) * 4];
                tiles[(size_t)r * tw + c] = (uint8_t)((p[0] > 127 ? 1 : 0) | (p[1] > 127 ? 2 : 0));
            }
        nearest(before ? before : now, false);
        glActiveTexture(GL_TEXTURE0);
        nearest(now, false);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was_fb);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    if (blend) glEnable(GL_BLEND);
    glUseProgram(gl_.program);
    return ok;
}

}  // namespace render
