.section .rodata
.balign 16
.global test_adts
test_adts:
.incbin "tests/media/format18.aac"
.global test_adts_end
test_adts_end:
.balign 4
.global test_adts_size
test_adts_size:
.long test_adts_end - test_adts
.balign 16
.global test_crc32
test_crc32:
.incbin "tests/media/format18-audio-crc32.bin"
.global test_crc32_end
test_crc32_end:
.balign 4
.global test_crc32_size
test_crc32_size:
.long test_crc32_end - test_crc32
.balign 16
.global test_mp4
test_mp4:
.incbin "tests/media/format18.mp4"
.global test_mp4_end
test_mp4_end:
.balign 4
.global test_mp4_size
test_mp4_size:
.long test_mp4_end - test_mp4
.balign 16
.global test_video_crc32
test_video_crc32:
.incbin "tests/media/format18-video-crc32.bin"
.global test_video_crc32_end
test_video_crc32_end:
.balign 4
.global test_video_crc32_size
test_video_crc32_size:
.long test_video_crc32_end - test_video_crc32
.section .note.GNU-stack,"",@progbits
