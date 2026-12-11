set architecture aarch64
set pagination off
set print pretty on
target remote 127.0.0.1:1234
break *boot_error
tbreak *gateway_ready_checkpoint
continue
printf "\n===== Gateway Boot Test =====\n"
p/x boot_result
p gateway_state
p/x boot_magic
p bss_probe
if $pc == (unsigned long)&gateway_ready_checkpoint
    if boot_result == 0 && gateway_state == 1
        printf "Boot test: PASS\n"
    else
        printf "Boot test: FAIL\n"
    end
    p 'sensor.c'::stats
    p 'sensor.c'::threshold
    if 'sensor.c'::stats.count == 8 && 'sensor.c'::stats.sum == 2350 && 'sensor.c'::stats.average == 293 && 'sensor.c'::stats.min == 248 && 'sensor.c'::stats.max == 412 && 'sensor.c'::stats.alarm_bitmap == 0x48 && 'sensor.c'::stats.alarm_count == 2 && 'sensor.c'::threshold == 350
        printf "Sensor test: PASS\n"
    else
        printf "Sensor test: FAIL\n"
    end
else
    printf "Boot test: FAIL - unexpected stop\n"
end
info registers sp pc x29 x30
p/d (unsigned long)&__stack_top - (unsigned long)$sp
