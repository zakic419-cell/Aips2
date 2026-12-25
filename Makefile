EE_BIN = nettest.elf
EE_OBJS = main.o ps2dev9_irx.o netman_irx.o smap_irx.o
EE_LIBS = -ldebug -lpatches -lnetman -lps2ip

all: $(EE_BIN)

ps2dev9_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/ps2dev9.irx $@ DEV9_irx
netman_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/netman.irx $@ NETMAN_irx
smap_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/smap.irx $@ SMAP_irx

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
