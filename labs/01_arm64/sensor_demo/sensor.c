#include "sensor.h"
#include "sensor_asm.h"
#include "bitops.h"

volatile uint32_t sensor_status = SENSOR_READY;


// 统计一个整数中 1 的数量
static uint32_t count_bits(uint32_t bitmap)
{
    uint32_t count = 0;

    while (bitmap != 0)
    {
        bitmap &= bitmap - 1U;

        count++;
    }

    return count;
}


int sensor_process(const int32_t *samples,
                   size_t count,
                   int32_t threshold,
                   SensorResult *result)
{
    // 清除上一次处理的状态
    reg_clear_bits(
        &sensor_status,
        SENSOR_RUNNING |
        SENSOR_DATA_VALID |
        SENSOR_ALARM |
        SENSOR_ERROR
    );

    // 参数检查
    if (samples == NULL ||
        result == NULL ||
        count == 0 ||
        count > SENSOR_MAX_SAMPLES)
    {
        reg_set_bits(
            &sensor_status,
            SENSOR_ERROR
        );

        if (result != NULL)
        {
            *result = (SensorResult){0};

            result->status = sensor_status;
        }

        return -1;
    }

    *result = (SensorResult){0};

    // 开始数据处理
    reg_set_bits(
        &sensor_status,
        SENSOR_RUNNING
    );

    // 调用独立汇编函数
    result->sum =
        asm_sum(samples, count);

    result->min =
        asm_min(samples, count);

    result->max =
        asm_max(samples, count);

    result->average =
        (int32_t)(result->sum / (int64_t)count);

    result->count = (uint32_t)count;

    // 异常数据检测
    result->abnormal_bitmap =
        asm_abnormal_bitmap(
            samples,
            count,
            threshold
        );

    result->abnormal_count =
        count_bits(result->abnormal_bitmap);

    // 结束数据处理
    reg_clear_bits(
        &sensor_status,
        SENSOR_RUNNING
    );

    reg_set_bits(
        &sensor_status,
        SENSOR_DATA_VALID
    );

    // 如果存在异常数据，则设置报警状态
    if (result->abnormal_count != 0)
    {
        reg_set_bits(
            &sensor_status,
            SENSOR_ALARM
        );
    }

    result->status = sensor_status;

    return 0;
}