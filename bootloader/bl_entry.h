#ifndef BL_ENTRY_H
#define BL_ENTRY_H

/* Non-zero if a Spectra bootloader is installed and this app was built for it
 * (make BOOTLOADER=1). */
int  bl_present(void);

/* Hand over to the bootloader. Does not return. Call it after printing any
 * reply; it waits for the UART to finish sending. */
void bl_enter(void);

#endif /* BL_ENTRY_H */
