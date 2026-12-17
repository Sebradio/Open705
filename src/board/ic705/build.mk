# The IC-705: upstream's sources, object order, flags and link addresses as
# they were. Another board's build.mk may also replace BOOT_SRC or APP_SRC.
BOOT_LINK := boot/link.ld
APP_LINK  := rtos/app.ld
BOOT_LOAD := 0x20700000
APP_LOAD  := 0x20100000
