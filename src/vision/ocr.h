/* Text in video frames (PP-OCRv5 mobile, ONNX Runtime; local "文字识别" component). Used to find where text is and
   how big it is (close-ups for the vision model) and as a hint of what it says. Thread-safe (serialised). */
#ifndef UW_OCR_H
#define UW_OCR_H

#include "../base/base.h"

typedef struct OcrLine {
    char text[256];
    f32  conf;                  /* mean of the per-character probabilities, 0..1 */
    f32  x, y, w, h;            /* box in the image's pixels */
} OcrLine;

bool ocr_available(char *why, size_t n);      /* component installed and the runtime loads */
/* rgba: w x h. Lines sorted top-to-bottom, left-to-right (vec, uw_vec_free). */
bool ocr_run(const u8 *rgba, int w, int h, OcrLine **out, char *err, size_t errn);
void ocr_shutdown(void);

#endif
