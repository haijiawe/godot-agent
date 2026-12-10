# G236 real-media fixtures

Used by `tests/g236_real_media.py` to check whether a real gateway/model can
consume the attachment types the engine can send.

| File | Content | Expected understanding |
|---|---|---|
| `secret.pdf` | one page, text `The secret word is BANANA.` | `banana` |
| `secret.wav` | Windows SAPI speech, `The secret word is banana.` | `banana` |
| `secret.mp4` | 1.5 s red then 1.5 s blue, 320×240, MPEG-4 part 2 | `红`, `蓝` |

The MP4 was generated with:

```text
ffmpeg -f lavfi -i color=c=red:s=320x240:d=1.5 \
       -f lavfi -i color=c=blue:s=320x240:d=1.5 \
       -filter_complex "[0:v][1:v]concat=n=2:v=1:a=0" \
       -c:v mpeg4 -pix_fmt yuv420p \
       -movflags frag_keyframe+empty_moov -f mp4 secret.mp4
```

These are probe inputs, not product assets. The current local
`auto/deepseek-v4.1-flash` gateway rejects or cannot read all three; see
`docs/evidence/g236/real-media.txt`.
