/*
 * Copyright (c) 2021 Arm Limited and Contributors. All rights reserved.
 *
 * SPDX-License-Identifier: Apache-2.0
 * 
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>

#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"

#include "pdm_microphone.pio.h"

#include "OpenPDMFilter.h"
#include "pdm/pdm_microphone.h"

//#include "board_defines.h"

STATIC machine_pdm_obj_t* machine_pdm_obj[MAX_PDM_RP2] = {NULL, NULL};

STATIC const PIO pio_instances[NUM_PIOS] = {pio0, pio1};

STATIC void dma_irq0_handler(void);
STATIC void dma_irq1_handler(void);
STATIC void machine_pdm_deinit(machine_pdm_obj_t *self);

//-----------------------------------------------------------------------------------
//-----------------------------------------------------------------------------------

// function is used in IRQ context
STATIC void empty_dma(machine_pdm_obj_t *self, uint8_t *dma_buffer_p) {
    if (ringbuf_available_space(&self->ring_buffer) < self->sizeof_half_dma_buffer_in_bytes) {
        ++self->overrun_blocks;
        return;
    }
    for (uint32_t i = 0; i < self->sizeof_half_dma_buffer_in_bytes; i += sizeof(uint32_t)) {
        uint32_t word;
        memcpy(&word, dma_buffer_p + i, sizeof(word));
        if (!ringbuf_push(&self->ring_buffer, word)) return;
    }
}

STATIC void irq_configure(machine_pdm_obj_t *self) {
    if (self->pdm_id == 0) {
        irq_add_shared_handler(DMA_IRQ_0, dma_irq0_handler, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
        irq_set_enabled(DMA_IRQ_0, true);
    } else {
        irq_add_shared_handler(DMA_IRQ_1, dma_irq1_handler, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
        irq_set_enabled(DMA_IRQ_1, true);
    }
}

STATIC void irq_deinit(machine_pdm_obj_t *self) {
    if (self->pdm_id == 0) {
        irq_remove_handler(DMA_IRQ_0, dma_irq0_handler);
    } else {
        irq_remove_handler(DMA_IRQ_1, dma_irq1_handler);
    }
}

STATIC void gpio_init_pdm(PIO pio, uint8_t sm, mp_hal_pin_obj_t pin_num, uint8_t pin_val, gpio_dir_t pin_dir) {
    uint32_t pinmask = 1 << pin_num;
    pio_sm_set_pins_with_mask(pio, sm, pin_val << pin_num, pinmask);
    pio_sm_set_pindirs_with_mask(pio, sm, pin_dir << pin_num, pinmask);
    pio_gpio_init(pio, pin_num);
}

STATIC void gpio_configure(machine_pdm_obj_t *self) {
    gpio_init_pdm(self->pio, self->sm, self->gpio_clk, 0, GP_OUTPUT);
    gpio_init_pdm(self->pio, self->sm, self->gpio_data, 0, GP_INPUT);
}

STATIC int pio_configure(machine_pdm_obj_t *self) {
    self->pio_program = &pdm_microphone_data_program;

    // find a PIO with a free state machine and adequate program space
    PIO candidate_pio;
    bool is_free_sm;
    bool can_add_program;
    for (uint8_t p = 0; p < NUM_PIOS; p++) {
        candidate_pio = pio_instances[p];
        is_free_sm = false;
        can_add_program = false;

        for (uint8_t sm = 0; sm < NUM_PIO_STATE_MACHINES; sm++) {
            if (!pio_sm_is_claimed(candidate_pio, sm)) {
                is_free_sm = true;
                break;
            }
        }

        if (pio_can_add_program(candidate_pio,  self->pio_program)) {
            can_add_program = true;
        }

        if (is_free_sm && can_add_program) {
            break;
        }
    }

    if (!is_free_sm) {
        //mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("no free state machines"));
        return -1;
    }

    if (!can_add_program) {
        //mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("not enough PIO program space"));
        return -2;
    }

    self->pio = candidate_pio;
    self->sm = pio_claim_unused_sm(self->pio, false);
    self->prog_offset = pio_add_program(self->pio, self->pio_program);
    

    // PIO generated function
    float clk_div = clock_get_hz(clk_sys) / (self->rate * PDM_DECIMATION * 4.0);
    pdm_microphone_data_init(self->pio, self->sm, self->prog_offset,
        clk_div, self->gpio_data, self->gpio_clk);

    return 0;
}

STATIC void pio_deinit(machine_pdm_obj_t *self) {
    if (self->pio) {
        pio_sm_set_enabled(self->pio, self->sm, false);
        pio_sm_unclaim(self->pio, self->sm);
        pio_remove_program(self->pio, self->pio_program, self->prog_offset);
    }
}

STATIC int dma_configure(machine_pdm_obj_t *self) {
    uint8_t num_free_dma_channels = 0;
    for (uint8_t ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if (!dma_channel_is_claimed(ch)) {
            num_free_dma_channels++;
        }
    }
    if (num_free_dma_channels < PDM_NUM_DMA_CHANNELS) {
        //mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("cannot claim 2 DMA channels"));
        return -1;
    }

    for (uint8_t ch = 0; ch < PDM_NUM_DMA_CHANNELS; ch++) {
        self->dma_channel[ch] = dma_claim_unused_channel(false);
    }

    // The DMA channels are chained together.  The first DMA channel is used to access
    // the top half of the DMA buffer.  The second DMA channel accesses the bottom half of the DMA buffer.
    // With chaining, when one DMA channel has completed a data transfer, the other
    // DMA channel automatically starts a new data transfer.
    enum dma_channel_transfer_size dma_size = DMA_SIZE_8;
    for (uint8_t ch = 0; ch < PDM_NUM_DMA_CHANNELS; ch++) {
        dma_channel_config dma_config = dma_channel_get_default_config(self->dma_channel[ch]);
        channel_config_set_transfer_data_size(&dma_config, dma_size);
        channel_config_set_chain_to(&dma_config, self->dma_channel[(ch + 1) % PDM_NUM_DMA_CHANNELS]);

        uint8_t *dma_buffer = self->dma_buffer + (self->sizeof_half_dma_buffer_in_bytes * ch);
        channel_config_set_dreq(&dma_config, pio_get_dreq(self->pio, self->sm, false));
        channel_config_set_read_increment(&dma_config, false);
        channel_config_set_write_increment(&dma_config, true);
        dma_channel_configure(self->dma_channel[ch],
            &dma_config,
            dma_buffer,                                             // dest = DMA buffer
            (void *)&self->pio->rxf[self->sm],                      // src = PIO RX FIFO
            self->sizeof_half_dma_buffer_in_bytes,
            false);
    }

    for (uint8_t ch = 0; ch < PDM_NUM_DMA_CHANNELS; ch++) {
        dma_irqn_acknowledge_channel(self->pdm_id, self->dma_channel[ch]);  // clear pending.  e.g. from SPI
        dma_irqn_set_channel_enabled(self->pdm_id, self->dma_channel[ch], true);
    }
    return 0;
}

STATIC void dma_deinit(machine_pdm_obj_t *self) {
    // Disable both IRQs and both chains before aborting either channel.
    for (unsigned i = 0; i < PDM_NUM_DMA_CHANNELS; ++i) {
        int channel = self->dma_channel[i];
        dma_irqn_set_channel_enabled(self->pdm_id, channel, false);
        dma_channel_config cfg = dma_get_channel_config(channel);
        channel_config_set_chain_to(&cfg, channel);
        dma_channel_set_config(channel, &cfg, false);
    }
    for (unsigned i = 0; i < PDM_NUM_DMA_CHANNELS; ++i) {
        int channel = self->dma_channel[i];
        dma_channel_abort(channel);
        dma_irqn_acknowledge_channel(self->pdm_id, channel);
        dma_channel_unclaim(channel);
    }
}

STATIC void dma_irq_handler(uint8_t irq_index) {
    machine_pdm_obj_t *self = machine_pdm_obj[irq_index];
    if (!self) return;
    for (unsigned i = 0; i < PDM_NUM_DMA_CHANNELS; ++i) {
        int channel = self->dma_channel[i];
        if (!dma_irqn_get_channel_status(irq_index, channel)) continue;
        uint8_t *buffer = self->dma_buffer + i * self->sizeof_half_dma_buffer_in_bytes;
        dma_irqn_acknowledge_channel(irq_index, channel);
        empty_dma(self, buffer);
        dma_channel_set_write_addr(channel, buffer, false);
    }
}

STATIC void dma_irq0_handler(void) {
    dma_irq_handler(0);
}

STATIC void dma_irq1_handler(void) {
    dma_irq_handler(1);
}

STATIC int machine_pdm_init_helper(machine_pdm_obj_t *self,
              mp_hal_pin_obj_t gpio_data, mp_hal_pin_obj_t gpio_clk) {
    //
    // ---- Check validity of arguments ----
    //

    // The PDM input and one-bit clock sideset need distinct GPIOs.
    if (gpio_clk == gpio_data || gpio_clk >= NUM_BANK0_GPIOS || gpio_data >= NUM_BANK0_GPIOS) {
        // Invalid GPIO assignment.
        return -1;
    }

    // is Ibuf valid?
    uint32_t ring_buffer_len = 8 * PDM_SIZEOF_DMA_READ_BUFFER_IN_BYTES + sizeof(uint32_t);
    self->ring_buffer_storage = m_new(uint8_t, ring_buffer_len);
    if (!self->ring_buffer_storage) return -3;
    ringbuf_init(&self->ring_buffer, (uint32_t *)self->ring_buffer_storage, ring_buffer_len);

    self->gpio_data = gpio_data;
    self->gpio_clk = gpio_clk;
    self->rate = PDM_SIZEOF_DMA_BUFFER_IN_SAMPLES*1000;

    memset(self->dma_buffer, 0, PDM_SIZEOF_DMA_BUFFER_IN_BYTES);

    self->raw_buffer_size = PDM_SIZEOF_DMA_READ_BUFFER_IN_BYTES;
    self->sizeof_half_dma_buffer_in_bytes = self->raw_buffer_size / 2;

    self->filter.Fs = self->rate;
    self->filter.LP_HZ = self->rate / 2;
    self->filter.HP_HZ = 10;
    self->filter.In_MicChannels = 1;
    self->filter.Out_MicChannels = 1;
    self->filter.Decimation = PDM_DECIMATION;
    self->filter.MaxVolume = 64;
    self->filter.Gain = 16;

    self->filter_volume = self->filter.MaxVolume;

    Open_PDM_Filter_Init(&self->filter);

    int err = pio_configure(self);
    if (err != 0) {
        free(self->ring_buffer_storage);
        return err;
    }
    gpio_configure(self);
    err = dma_configure(self);
    if (err != 0) {
        pio_deinit(self);
        free(self->ring_buffer_storage);
        return err;
    }
    irq_configure(self);
    return 0;
}

STATIC machine_pdm_obj_t* machine_pdm_make_new(uint8_t pdm_id,
              mp_hal_pin_obj_t gpio_data, mp_hal_pin_obj_t gpio_clk) {
    if (pdm_id >= MAX_PDM_RP2) {
        return NULL;
    }

    machine_pdm_obj_t *self;
    // Deinit a machine if it already created
    if (machine_pdm_obj[pdm_id] != NULL) { 
        self = machine_pdm_obj[pdm_id];
        machine_pdm_deinit(self);
    }

    self = calloc(1, sizeof(*self));
    if (!self) return NULL;
    machine_pdm_obj[pdm_id] = self;
    self->pdm_id = pdm_id;

    if (machine_pdm_init_helper(self, gpio_data, gpio_clk) != 0) {
        machine_pdm_obj[pdm_id] = NULL;
        free(self);
        return NULL;
    }
    return self;
}

STATIC void machine_pdm_deinit(machine_pdm_obj_t *self){
    // use self->pio as in indication that I2S object has already been de-initialized
    if (self != NULL) {
        pio_sm_set_enabled(self->pio, self->sm, false);
        dma_deinit(self);
        irq_deinit(self);
        pio_deinit(self);

        self->pio = NULL;  // flag object as de-initialized
        machine_pdm_obj[self->pdm_id] = NULL;

        free(self->ring_buffer_storage);
        free(self);
    }
}

int machine_pdm_read_stream(machine_pdm_obj_t *self, int16_t* buffer, size_t samples) {
    if (!self || !buffer || samples < PDM_SIZEOF_DMA_BUFFER_IN_SAMPLES) return 0;
    int filter_stride = (self->filter.Fs / 1000);
    samples = (samples / filter_stride) * filter_stride;

    if (samples > PDM_SIZEOF_DMA_BUFFER_IN_SAMPLES) {
        samples = PDM_SIZEOF_DMA_BUFFER_IN_SAMPLES;
    }

    memset(self->read_raw_buffer, 0x0, self->raw_buffer_size);

    //printf("Ring buffer raw_buffer_size = %d. \n", self->raw_buffer_size);

    uint32_t available_data_bytes = ringbuf_available_data(&self->ring_buffer);
    if(available_data_bytes < self->raw_buffer_size){
        //printf("Ring buffer available data is too low %d \n", available_data_bytes);
        return 0;
    }

    // Read data from ring buffer

    uint32_t num_bytes_needed_from_ringbuf = self->raw_buffer_size;
    uint32_t num_of_items = (num_bytes_needed_from_ringbuf / RING_BUF_ITEM_SIZE_IN_BYTES);

    //printf("Ring buffer pop: raw_buffer_size = %d. num_bytes_needed_from_ringbuf =  %d.  num_of_items = %d \n", self->raw_buffer_size, num_bytes_needed_from_ringbuf, num_of_items);

    for(uint32_t a_index = 0; a_index < num_of_items; a_index++){
        uint32_t word;
        if (!ringbuf_pop(&self->ring_buffer, &word)) return 0;
        memcpy(self->read_raw_buffer + a_index * sizeof(word), &word, sizeof(word));
    }

    uint8_t* in = self->read_raw_buffer;
    int16_t* out = buffer;

    for (int i = 0; i < samples; i += filter_stride) {
#if PDM_DECIMATION == 64
        Open_PDM_Filter_64(in, (uint16_t *)out, self->filter_volume, &self->filter);
#elif PDM_DECIMATION == 128
        Open_PDM_Filter_128(in, (uint16_t *)out, self->filter_volume, &self->filter);
#else
        #error "Unsupported PDM_DECIMATION value!"
#endif

        in += filter_stride * (PDM_DECIMATION / 8);
        out += filter_stride;
    }
    return samples;
}
//----------------------------------------------------------------------------
//----------------------------------------------------------------------------


machine_pdm_obj_t* create_machine_pdm(uint8_t pdm_id,
              mp_hal_pin_obj_t gpio_data, mp_hal_pin_obj_t gpio_clk)
{
    machine_pdm_obj_t *self = machine_pdm_make_new(pdm_id, gpio_data, gpio_clk);
    if (self) {
        dma_channel_start(self->dma_channel[0]);
        pio_sm_set_enabled(self->pio, self->sm, true);
    }
    return self;
}

// Prepare both microphones before enabling either PDM clock.
machine_pdm_obj_t *create_machine_pdm_stopped(uint8_t id, uint data, uint clk) {
    return machine_pdm_make_new(id, data, clk);
}

bool machine_pdm_start_pair(machine_pdm_obj_t *left, machine_pdm_obj_t *right) {
    if (!left || !right || left == right || left->pio != right->pio) return false;
    dma_start_channel_mask((1u << left->dma_channel[0]) | (1u << right->dma_channel[0]));
    pio_enable_sm_mask_in_sync(left->pio, (1u << left->sm) | (1u << right->sm));
    return true;
}
