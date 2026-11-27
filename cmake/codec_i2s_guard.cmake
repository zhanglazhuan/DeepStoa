# Keep the codec's paired TX disabled if slot/DMA reconfiguration fails.
# Apply after project() so Component Manager has materialized the dependency.
idf_component_get_property(codec_dir espressif__esp_codec_dev COMPONENT_DIR)
set(codec_i2s_source "${codec_dir}/platform/audio_codec_data_i2s.c")
file(READ "${codec_i2s_source}" codec_i2s_content)
set(codec_i2s_before [=[        ret = set_drv_fs(channel, true, bits_per_sample, i2s_data->clk_src, fs);
        _i2s_drv_enable(paired, true, true);]=])
set(codec_i2s_after [=[        ret = set_drv_fs(channel, true, bits_per_sample, i2s_data->clk_src, fs);
        if (ret != ESP_CODEC_DEV_OK) {
            return ret;
        }
        ret = _i2s_drv_enable(paired, true, true);]=])
string(FIND "${codec_i2s_content}" "${codec_i2s_after}" codec_guard_found)
if(codec_guard_found EQUAL -1)
    string(FIND "${codec_i2s_content}" "${codec_i2s_before}" codec_original_found)
    if(codec_original_found EQUAL -1)
        message(FATAL_ERROR "Codec I2S source changed: review paired TX reconfiguration error handling")
    endif()
    string(REPLACE "${codec_i2s_before}" "${codec_i2s_after}" codec_i2s_content "${codec_i2s_content}")
    file(WRITE "${codec_i2s_source}" "${codec_i2s_content}")
endif()

# esp_codec_dev_open must propagate data-interface errors before enabling DMA.
set(codec_open_source "${codec_dir}/esp_codec_dev.c")
file(READ "${codec_open_source}" codec_open_content)
set(codec_open_before [=[    if (data_if->set_fmt) {
        data_if->set_fmt(data_if, dev->dev_caps, fs);
    }
    if (data_if->enable) {
        data_if->enable(data_if, dev->dev_caps, true);
    }]=])
set(codec_open_after [=[    if (data_if->set_fmt) {
        int ret = data_if->set_fmt(data_if, dev->dev_caps, fs);
        if (ret != ESP_CODEC_DEV_OK) {
            dev->input_opened = false;
            dev->output_opened = false;
            return ret;
        }
    }
    if (data_if->enable) {
        int ret = data_if->enable(data_if, dev->dev_caps, true);
        if (ret != ESP_CODEC_DEV_OK) {
            data_if->enable(data_if, dev->dev_caps, false);
            dev->input_opened = false;
            dev->output_opened = false;
            return ret;
        }
    }]=])
string(FIND "${codec_open_content}" "${codec_open_after}" codec_open_guard_found)
if(codec_open_guard_found EQUAL -1)
    string(FIND "${codec_open_content}" "${codec_open_before}" codec_open_original_found)
    if(codec_open_original_found EQUAL -1)
        message(FATAL_ERROR "Codec open source changed: review data interface error handling")
    endif()
    string(REPLACE "${codec_open_before}" "${codec_open_after}" codec_open_content "${codec_open_content}")
    file(WRITE "${codec_open_source}" "${codec_open_content}")
endif()
