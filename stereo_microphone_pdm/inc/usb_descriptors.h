/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2020 Jerzy Kasenbreg
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

#ifndef _USB_DESCRIPTORS_H_
#define _USB_DESCRIPTORS_H_

//--------------------------------------------------------------------+
// UAC1 DESCRIPTOR TEMPLATES - FULL-SPEED PDM MICROPHONE
//--------------------------------------------------------------------+

// Entity IDs are arbitrary, unique within this audio function.
// Signal path: physical microphone (1) -> Feature Unit (2) -> USB (3).
// The streaming interface links to the USB Output Terminal.
#define UAC1_ENTITY_MIC_INPUT_TERMINAL  0x01
#define UAC1_ENTITY_MIC_FEATURE_UNIT    0x02
#define UAC1_ENTITY_MIC_OUTPUT_TERMINAL 0x03
// Separate AudioControl interrupt IN endpoint (RP2040); not audio data.
#define MIC_UAC1_STATUS_EP 0x82
#define MIC_UAC1_STATUS_DESC_LEN 7
// Feature Unit exposes mute and volume for master and each logical channel.
#define MIC_UAC1_CONTROLS (AUDIO10_FU_CONTROL_BM_MUTE | AUDIO10_FU_CONTROL_BM_VOLUME)
// Class-specific AC body length, excluding the AC header itself.
#define MIC_UAC1_AC_BODY_LEN (TUD_AUDIO10_DESC_INPUT_TERM_LEN + TUD_AUDIO10_DESC_FEATURE_UNIT_LEN(2) + TUD_AUDIO10_DESC_OUTPUT_TERM_LEN)
// Total audio function descriptor length (excludes configuration header).
// Includes AudioControl and both alternate settings of AudioStreaming.
#define TUD_AUDIO_MIC_2_CH_1_FORMAT_DESC_LEN (\
    MIC_UAC1_STATUS_DESC_LEN + TUD_AUDIO10_DESC_STD_AC_LEN + TUD_AUDIO10_DESC_CS_AC_LEN(1) + MIC_UAC1_AC_BODY_LEN \
    + 2 * TUD_AUDIO10_DESC_STD_AS_LEN + TUD_AUDIO10_DESC_CS_AS_INT_LEN \
    + TUD_AUDIO10_DESC_TYPE_I_FORMAT_LEN(1) + TUD_AUDIO10_DESC_STD_AS_ISO_EP_LEN \
    + TUD_AUDIO10_DESC_CS_AS_ISO_EP_LEN)

// Fixed-rate asynchronous stereo microphone (16-bit PCM, 16 kHz in tusb_config.h).
// UAC1 uses the AC header to associate interfaces; no IAD or Clock Source Entity.
// _stridx: AudioControl interface string index; _epin: USB IN endpoint address.
// The capture clock determines the sample production rate; no feedback endpoint.
// Only one discrete frequency is advertised, so endpoint rate control is disabled.
#define TUD_AUDIO_MIC_2_CH_1_FORMAT_DESCRIPTOR(_stridx, _epin) \
    /* Standard AC Interface Descriptor (4.3.1) */ \
    TUD_AUDIO10_DESC_STD_AC(/*_itfnum*/ ITF_NUM_AUDIO_CONTROL, /*_nEPs*/ 1, /*_stridx*/ _stridx), \
    /* Class-Specific AC Interface Header Descriptor (4.3.2) */ \
    TUD_AUDIO10_DESC_CS_AC(/*_bcdADC*/ 0x0100, /*_totallen*/ MIC_UAC1_AC_BODY_LEN, /*_itf*/ ITF_NUM_AUDIO_STREAMING_MIC), \
    /* Input Terminal Descriptor (4.3.2.1) - physical PDM microphone */ \
    /* Two logical channels: front left and front right. */ \
    TUD_AUDIO10_DESC_INPUT_TERM(/*_termid*/ UAC1_ENTITY_MIC_INPUT_TERMINAL, /*_termtype*/ AUDIO_TERM_TYPE_IN_GENERIC_MIC, /*_assocTerm*/ 0, /*_nchannels*/ 2, /*_channelcfg*/ (AUDIO10_CHANNEL_CONFIG_LEFT_FRONT | AUDIO10_CHANNEL_CONFIG_RIGHT_FRONT), /*_idxchannelnames*/ 0, /*_stridx*/ 0), \
    /* Feature Unit Descriptor (4.3.2.5) - master and individual channel mute/volume */ \
    TUD_AUDIO10_DESC_FEATURE_UNIT(/*_unitid*/ UAC1_ENTITY_MIC_FEATURE_UNIT, /*_srcid*/ UAC1_ENTITY_MIC_INPUT_TERMINAL, /*_stridx*/ 0, /*_ctrlmaster*/ MIC_UAC1_CONTROLS, /*_ctrlch1*/ MIC_UAC1_CONTROLS, /*_ctrlch2*/ MIC_UAC1_CONTROLS), \
    /* Output Terminal Descriptor (4.3.2.2) - USB streaming to host */ \
    TUD_AUDIO10_DESC_OUTPUT_TERM(/*_termid*/ UAC1_ENTITY_MIC_OUTPUT_TERMINAL, /*_termtype*/ AUDIO_TERM_TYPE_USB_STREAMING, /*_assocTerm*/ 0, /*_srcid*/ UAC1_ENTITY_MIC_FEATURE_UNIT, /*_stridx*/ 0), \
    /* Standard AC interrupt endpoint: 2-byte UAC1 status word, poll every 8 ms. */ \
    MIC_UAC1_STATUS_DESC_LEN, TUSB_DESC_ENDPOINT, MIC_UAC1_STATUS_EP, TUSB_XFER_INTERRUPT, 2, 0, 8, \
    /* Standard AS Interface Descriptor (4.5.1) - Alternate 0, zero bandwidth */ \
    TUD_AUDIO10_DESC_STD_AS_INT(/*_itfnum*/ ITF_NUM_AUDIO_STREAMING_MIC, /*_altset*/ 0, /*_nEPs*/ 0, /*_stridx*/ 0), \
    /* Standard AS Interface Descriptor (4.5.1) - Alternate 1, active capture (one IN endpoint) */ \
    TUD_AUDIO10_DESC_STD_AS_INT(/*_itfnum*/ ITF_NUM_AUDIO_STREAMING_MIC, /*_altset*/ 1, /*_nEPs*/ 1, /*_stridx*/ 0), \
    /* Class-Specific AS Interface Descriptor (4.5.2) - linked to USB Output Terminal */ \
    TUD_AUDIO10_DESC_CS_AS_INT(/*_termid*/ UAC1_ENTITY_MIC_OUTPUT_TERMINAL, /*_delay*/ 0, /*_formattype*/ AUDIO10_DATA_FORMAT_TYPE_I_PCM), \
    /* Type I Format Type Descriptor (2.2.5, Audio Data Formats) - fixed-rate PCM */ \
    TUD_AUDIO10_DESC_TYPE_I_FORMAT(/*_nrchannels*/ 2, /*_subframesize*/ CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_TX, /*_bitresolution*/ CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_TX, /*_freqs*/ CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE), \
    /* Standard AS Isochronous Audio Data Endpoint Descriptor (4.6.1.1) */ \
    /* Asynchronous IN, 1 ms Full-Speed interval, no synchronization endpoint. */ \
    TUD_AUDIO10_DESC_STD_AS_ISO_EP(/*_ep*/ _epin, /*_attr*/ (TUSB_XFER_ISOCHRONOUS | TUSB_ISO_EP_ATT_ASYNCHRONOUS), /*_maxEPsize*/ CFG_TUD_AUDIO_FUNC_1_EP_IN_SZ_MAX, /*_interval*/ 1, /*_sync_ep*/ 0), \
    /* Class-Specific AS Isochronous Audio Data Endpoint Descriptor (4.6.1.2) */ \
    /* No sampling-frequency or pitch control; no specified lock delay. */ \
    TUD_AUDIO10_DESC_CS_AS_ISO_EP(/*_attr*/ 0, /*_lockdelayunits*/ AUDIO10_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, /*_lockdelay*/ 0)

#endif
