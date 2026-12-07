# nanohrtf (vendored)

The owner's own HRTF binauralizer, copied unchanged from
https://github.com/floration/microhrtf at commit `2861301` (only the 48 kHz data table is kept).
Allowed under the no-third-party-code rule because the owner wrote it.

To update: copy `nanohrtf.h`, `nanohrtf.cpp`, `nanohrtf_core.inl` and `nanohrtf_data_48000Hz.h`
from a newer microhrtf checkout and note the commit here. `code/audio/audio.cpp` includes
`nanohrtf.cpp` into the exe's unity build with warnings silenced, so the files stay byte-identical
to upstream.

The HRIR data is SADIE II via OpenAL Soft (Apache-2.0); see the upstream README for the
interpolation/crossfade licensing note.
