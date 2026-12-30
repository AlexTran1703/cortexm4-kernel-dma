# One firmware image per (experiment, kernel). tools/run.py passes the right options; see its EXP and KERNELS tables.
#   make deps                       fetch CMSIS-NN at the commit used in the paper
#   make B=build/x [KERNEL=cmsis|reuse|packed|packed_split] [NETSET=five|ch12|image2d] [EXTRA="-D..."] [TARGET]
# TARGET: bench.elf (default), equal.elf (random equality test), probe.elf (load probes), stai.elf (needs ST Edge AI)
CROSS  ?= arm-none-eabi-
PYTHON ?= python
CC      = $(CROSS)gcc
B      ?= build/x
KERNEL ?= cmsis
NETSET ?= five
NND     = third_party/CMSIS-NN
NNREV   = 8101bfde2fe575a45ace782150fa98930239de0b
CPU     = -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16
CF      = $(CPU) -O3 -g -std=gnu11 -Wall -ffunction-sections -fdata-sections -Ifw -I$(B) -I$(NND)/Include
S       = $(NND)/Source
NN      = $(filter-out %_f16.c %_f32.c %_s16.c %_packed.c %pack_weights.c,$(wildcard $(S)/ConvolutionFunctions/*s8*.c $(S)/FullyConnectedFunctions/*_s8.c \
          $(S)/PoolingFunctions/*_s8.c $(S)/BasicMathFunctions/*_s8.c $(S)/NNSupportFunctions/*.c)) \
          $(S)/ConvolutionFunctions/arm_nn_mat_mult_kernel_s8_s16.c $(S)/ConvolutionFunctions/arm_nn_mat_mult_kernel_row_offset_s8_s16.c
ifneq ($(filter reuse equal_reuse,$(KERNEL)),)
NN     := $(filter-out %/arm_convolve_s8.c,$(NN)) fw/kernel_23.c
endif
ifneq ($(filter packed packed_split equal equal_reuse,$(KERNEL)),)
NN     += fw/kernel_pack.c
CF     += -DPACK=8
NETPACK = 8
endif
CF     += $(if $(filter packed_split,$(KERNEL)),-DSPLIT) $(if $(filter equal_reuse,$(KERNEL)),-DTEST23) $(EXTRA)
LIB     = $(patsubst %.c,$(B)/%.o,$(notdir $(sort $(NN))))
LINK    = $(CC) $(CPU) -Tfw/f411.ld -nostartfiles --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections $^ $(LDEXTRA) -lm -o $@ && $(CROSS)size $@
vpath %.c fw $(B) $(sort $(dir $(NN)))

$(B)/bench.elf: $(LIB) $(B)/main.o $(B)/startup.o $(B)/nets.o
	$(LINK)
$(B)/equal.elf: $(LIB) $(B)/startup.o $(B)/nets.o $(B)/equal_main.o
	$(LINK)
$(B)/probe.elf: $(LIB) $(B)/startup.o $(B)/nets.o $(B)/probe_main.o $(B)/probes.o
	$(LINK)
$(B)/%.o: %.c fw/nets.h fw/kernel_pack.h | $(NND)
	$(CC) $(CF) -c $< -o $@
$(B)/nets.c: tools/gen_nets.py
	$(PYTHON) $< $@ $(B)/nets.json $(NETSET) $(NETPACK)
$(B)/probes.c: tools/gen_probes.py
	$(PYTHON) $< $@ $(B)/probes.h $(B)/probes.json
$(B)/probe_main.o: $(B)/probes.c fw/main.c
$(B)/main.o: fw/io_main.c fw/scen_main.c
$(B)/equal_main.o $(B)/stai_main.o: fw/main.c

# ST Edge AI comparison: NET is cnn, ch12 or image2d; tools/gen_stai.py writes $(B)/$(NET).c
STAI   ?= $(STEDGEAI)/Middlewares/ST/AI
ONNXPY ?= $(PYTHON)
$(B)/$(NET).c $(B)/$(NET)_data.c &: tools/gen_stai.py
	$(ONNXPY) $< $(B) $(NET)
$(B)/stai_main.o: $(B)/$(NET).c
$(B)/stai.elf: CF += -I$(STAI)/Inc -DNET=$(NET) -DNETU=$(NETU) -DNET_DATA=$(NET)_data.h
$(B)/stai.elf: LDEXTRA = $(STAI)/Lib/GCC/ARMCortexM4/NetworkRuntime1100_CM4_GCC.a
$(B)/stai.elf: $(LIB) $(B)/startup.o $(B)/nets.o $(B)/stai_main.o $(B)/$(NET).o $(B)/$(NET)_data.o
	$(LINK)

deps: $(NND)
$(NND):
	git clone https://github.com/ARM-software/CMSIS-NN.git $@ && git -C $@ checkout -q $(NNREV)
clean:
	rm -rf build
.PHONY: deps clean
