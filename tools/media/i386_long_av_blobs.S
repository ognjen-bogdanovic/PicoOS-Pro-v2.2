.section .rodata
.balign 16
.global test_long_mp4
test_long_mp4:
.incbin "tests/media/format18-av-x4.mp4"
.global test_long_mp4_end
test_long_mp4_end:
.balign 4
.global test_long_mp4_size
test_long_mp4_size:
.long test_long_mp4_end - test_long_mp4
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
