#ifndef EVLAMP_EMBED_H_
#define EVLAMP_EMBED_H_

#define DECLARE_EMBED(name) \
    extern const char embed_##name[] asm("_binary_"#name"_start"); \
    extern const char embed_##name##_end[] asm("_binary_"#name"_end")

DECLARE_EMBED(jquery_js);
DECLARE_EMBED(styles_css);
DECLARE_EMBED(index_html);
DECLARE_EMBED(favicon_svg);
DECLARE_EMBED(favicon_ico);

#endif /* EVLAMP_EMBED_H_ */
