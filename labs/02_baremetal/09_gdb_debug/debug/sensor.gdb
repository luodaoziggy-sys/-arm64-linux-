set architecture aarch64
set pagination off
set print pretty on
target remote 127.0.0.1:1234
break *sensor_update
commands
    silent
    printf "Sensor ID=%u, Value=%d\n", ((struct Sensor *)$x0)->id, ((struct Sensor *)$x0)->value
    continue
end
break *debug_checkpoint
commands
    silent
    printf "\n===== Sensor Test Result =====\n"
    printf "Processed = %u\n", processed_count
    printf "Alarms = %u\n", alarm_count
    printf "Boot result = 0x%x\n", boot_result
    if boot_result == 0 && processed_count == 8 && alarm_count == 2
        printf "PASS\n"
    else
        printf "FAIL\n"
    end
end
continue
