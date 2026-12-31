# SPDX-License-Identifier: GPL-2.0

# platform driver
snd-soc-mt6983-afe-y := \
	mt6983-afe-pcm.o \
	mt6983-afe-clk.o \
	mt6983-afe-gpio.o \
	mt6983-dai-adda.o \
	mt6983-afe-control.o \
	mt6983-dai-i2s.o \
	mt6983-dai-hw-gain.o \
	mt6983-dai-src.o \
	mt6983-dai-pcm.o \
	mt6983-dai-tdm.o \
	mt6983-dai-hostless.o \
	mt6983-misc-control.o

obj-$(CONFIG_SND_SOC_MT6983) += snd-soc-mt6983-afe.o

# machine driver
obj-$(CONFIG_SND_SOC_MT6983_MT6338) += mt6983-mt6338.o
