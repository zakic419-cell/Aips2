EE_BIN = nettest.elf
EE_OBJS = main.o ps2dev9_irx.o netman_irx.o smap_irx.o roots_pem.o iomanX_irx.o fileXio_irx.o bdm_irx.o bdmfs_fatfs_irx.o usbd_irx.o usbmass_bd_irx.o ps2kbd_irx.o
EE_LIBS = -ldebug -lgskit -ldmakit -lpad -lkbd -lfileXio -lpatches -lnetman -lps2ip -lwolfssl -lm
EE_INCS += -I$(PS2SDK)/ports/include
EE_LDFLAGS += -L$(PS2SDK)/ports/lib

EE_INCS += -I$(GSKIT)/include
EE_LDFLAGS += -L$(GSKIT)/lib

all: $(EE_BIN)

ps2dev9_irx.c:
	$(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/ps2dev9.irx $@ DEV9_irx
netman_irx.c:
	$(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/netman.irx $@ NETMAN_irx
smap_irx.c:
	$(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/smap.irx $@ SMAP_irx

roots_pem.c:
	wget -q -O roots.pem https://pki.goog/roots.pem
	$(PS2SDK)/bin/bin2c roots.pem $@ ROOTS_pem

iomanX_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/iomanX.irx $@ IOMANX_irx
fileXio_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/fileXio.irx $@ FILEXIO_irx
bdm_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/bdm.irx $@ BDM_irx
bdmfs_fatfs_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/bdmfs_fatfs.irx $@ BDMFS_irx
usbd_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/usbd.irx $@ USBD_irx
usbmass_bd_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/usbmass_bd.irx $@ USBMASS_irx

ps2kbd_irx.c: ; $(PS2SDK)/bin/bin2c $(PS2SDK)/iop/irx/ps2kbd.irx $@ PS2KBD_irx

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal
