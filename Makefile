export APP_VERSION	:=	3.6.1

.PHONY: clean all ounce nx pc dist-bin
.NOTPARALLEL: all

ounce:
	$(MAKE) -f switch2/Makefile APP_VERSION=$(APP_VERSION)
	@cp -f build/nro/nro/hbmenu.nro hbmenu.nro
	@echo built ... hbmenu.nro

all: ounce nx pc

romfs:
	@mkdir -p romfs

romfs/assets.zip	:	romfs assets
	@rm -f romfs/assets.zip
	@zip -rj romfs/assets.zip assets

dist-bin:	romfs/assets.zip
	$(MAKE) -f Makefile.nx dist-bin

nx:	romfs/assets.zip
	env -u CFLAGS -u CPPFLAGS -u CXXFLAGS -u LIBNX -u PORTLIBS -u DEFINES $(MAKE) -f Makefile.nx APP_VERSION=$(APP_VERSION) DEFINES=
	@rm -f hbmenu.nacp hbmenu.elf
	@rm -f ounce-hbmenu.nro ounce-hbmenu.nacp ounce-hbmenu.elf
	@echo built ... hbmenu.nro

pc:	romfs/assets.zip
	$(MAKE) -f Makefile.pc

clean:
	@rm -Rf romfs
	@rm -f hbmenu.nro
	$(MAKE) -f switch2/Makefile clean
	$(MAKE) -f Makefile.pc clean
	$(MAKE) -f Makefile.nx clean
