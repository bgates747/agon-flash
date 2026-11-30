/*
 * Title:			Agon firmware upgrade utility
 * Author:			Jeroen Venema
 * Created:			17/12/2022
 * Last Updated:	13/04/2025
 * 
 * Modinfo:
 * 17/12/2022:		Initial version
 * 05/04/2022:		Changed timer to 5sec at reset.
 *                  Sends cls just before reset
 * 07/06/2023:		Included faster crc32, by Leigh Brown
 * 14/10/2023:		VDP update code, MOS update rewritten for simplicity
 * 02/11/2023:		Batched mode, rewrite of UI
 * 13/04/2025:      Ported to agondev
 * 22/04/2025:      echoVDP now asks for screen dimensions specifically
 *                  Added DEBUG options to debug updating VDP
 */

// DEBUG if set to 1:
// - PortC bit position 0 upon entry to vdp_update
// - PortC bit position 1 will flash during echoVDP, to show activity while the VDP isn't responding
#define DEBUG 0

#include "ez80f92.h"
#include <stdio.h>
#include <errno.h>
#include <ctype.h>
#include <mos_api.h>
#include "flash.h"
#include "agontimer.h"
#include "crc32.h"
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
#include "filesize.h"
#include "verified_ota.h"
#include "flashproof.h"

#define UNLOCKMATCHLENGTH 9
#define EXIT_FILENOTFOUND	4
#define EXIT_INVALIDPARAMETER	19
#define DEFAULT_MOSFIRMWARE	"MOS.bin"
#define DEFAULT_VDPFIRMWARE	"firmware.bin"

#define CMDUNKNOWN	0
#define CMDALL		1
#define CMDMOS		2
#define CMDVDP		3
#define CMDFORCE	4
#define CMDBATCH	5

int errno; // needed by standard library

bool		flashmos = false;
char		mosfilename[256];
FILE*       mosfilehandle;
uint32_t	moscrc;
bool		flashvdp = false;
char		vdpfilename[256];
FILE*       vdpfilehandle;
uint32_t	vdpcrc;
bool		optbatch = false;
bool		optforce = false;		// No y/n user input required

static bool structured;
static uint24_t prepared_mos_bytes;
char        message[256];

// separate putch function that doesn't rely on a running MOS firmware
// UART0 initialization done by MOS firmware previously
// This utility doesn't run without MOS to load it anyway
int putch(int c) {
	while((IO(UART0_LSR) & 0x40) == 0);
	IO(UART0_THR) = c;
	return c;
}

void outstring(const char *str) {
    while(*str) {
        putch(*str);
        str++;
    }
}

void beep(unsigned int number) {
	while(number--) {
		putch(7);
		delayms(250);
	}
}

uint8_t getCharAt(uint16_t x, uint16_t y) {
	delayms(20);
	putch(23);
	putch(0);
	putch(131);
	putch(x & 0xFF);
	putch((x >> 8) & 0xFF);
	putch(y & 0xFF);
	putch((y >> 8) & 0xFF);
	delayms(100);
    return getsysvar_scrchar();
}

static void vdp_ota_unlock(void) {
	putch(23);
	putch(0);
	putch(0xA1);
	putch(0);
	outstring("unlock");
}

bool vdp_ota_present(void) {
	char test[UNLOCKMATCHLENGTH];
	uint16_t n;

	vdp_ota_unlock();
	for(n = 0; n < sizeof test; n++) test[n] = getCharAt(n+8, 3);
	// 3 - line on-screen
	if(memcmp(test, "unlocked!",UNLOCKMATCHLENGTH) == 0) return true;
	else return false;
}

uint8_t mos_magicnumbers[] = {0xF3, 0xED, 0x7D, 0x5B, 0xC3};
#define MOS_MAGICLENGTH 5
bool containsMosHeader(uint8_t *filestart) {
	uint8_t n;
	bool match = true;

	for(n = 0; n < MOS_MAGICLENGTH; n++) if(mos_magicnumbers[n] != filestart[n]) match = false;
	return match;
}

uint8_t esp32_magicnumbers[] = {0x32, 0x54, 0xCD, 0xAB};
#define ESP32_MAGICLENGTH 4
#define ESP32_MAGICSTART 0x20
bool containsESP32Header(uint8_t *filestart) {
	uint8_t n;
	bool match = true;

	filestart += ESP32_MAGICSTART; // start of ESP32 magic header
	for(n = 0; n < ESP32_MAGICLENGTH; n++) {
		if(esp32_magicnumbers[n] != filestart[n]) match = false;
	}
	return match;
}

void print_version(void) {
	outstring("Agon firmware update utility v1.9\n\r\n\r");
}

void usage(void) {
	print_version();
	outstring("Usage: FLASH [all | [mos <filename>] [vdp <filename>] | batch] <-f>\n\r");
}

bool getResponse(void) {
	uint8_t response = 0;

	outstring("Flash firmware (y/n)?");
	while((response != 'y') && (response != 'n')) response = tolower(getch());
	if(response == 'n') outstring("\r\nUser abort\n\r\n\r");
	else outstring("\r\n\r\n");
	return response == 'y';
}

void askEscapeToContinue(void) {
	uint8_t response = 0;

	outstring("Press ESC to continue");
	while(response != 0x1B) response = tolower(getch());
	outstring("\r\n");
}

bool update_vdp(void) {
	uint24_t filesize;

	putch(12); // cls
	print_version();	
	outstring("Unlocking VDP updater...\r\n");

	filesize = getFileSize(vdpfilehandle->fhandle);
	if(structured) {
		// The tagged arm acknowledgement confirms unlock and the exact
		// incoming size. The legacy screen read is unnecessary here.
		vdp_ota_unlock();
		if(!flashproof_arm_vdp(filesize)) {
			outstring("VDP updater arm refused or timed out\r\n");
			return false;
		}
		outstring("VDP updater armed\r\n");
	} else if(!vdp_ota_present()) {
		outstring(" failed - OTA not present in current VDP\r\n\r\n");
		outstring("Program the VDP using Arduino / PlatformIO / esptool\r\n\r\n");
		return false;
	}
	// Do actual work here
	outstring("Updating VDP firmware\r\n");
	startVDPupdate(vdpfilehandle->fhandle, filesize);
    return true;
}

bool update_mos(char *filename) {
	uint32_t crcresult;
	uint24_t bytesread;
	char* ptr = (char*)BUFFER1;
	uint24_t counter, pagemax, lastpagebytes;
	uint24_t addressto,addressfrom;
	uint24_t filesize;
	int attempt;
	bool success = false;

	putch(12); // cls
	print_version();	
	
	outstring("Programming MOS firmware to ez80 flash...\r\n\r\n");
	outstring("Reading MOS firmware");
	if (prepared_mos_bytes) {
		filesize = prepared_mos_bytes;
		crcresult = moscrc;
	} else {
		filesize = getFileSize(mosfilehandle->fhandle);
		crc32_initialize();
		while((bytesread = fread(ptr, 1, BLOCKSIZE, mosfilehandle)) > 0) {
			crc32(ptr, bytesread);
			ptr += bytesread;
			putch('.');
		}
		crcresult = crc32_finalize();
	}
	outstring("\r\n");
	// Final memory check to given crc32
	if(crcresult != moscrc) {
		outstring("Error reading file to memory\r\n");
        if (structured) flashproof_finish_mos(filesize, crcresult, 1);
		return false;
	}
	outstring("\r\n");	
	// Actual work here	
	int max_attempts = prepared_mos_bytes ? 1 : 3;
    asm volatile("di"); // prohibit any access to the old MOS firmware
	attempt = 0;
	while((!success) && (attempt < max_attempts)) {
		// start address in flash
		addressto = FLASHSTART;
		addressfrom = BUFFER1;
		// Write attempt#
		if(attempt > 0) {
            sprintf(message,"Retry attempt #%d\r\n", attempt);
            outstring(message);
        }
		// Unprotect and erase flash
		outstring("Erasing flash... ");

		enableFlashKeyRegister();	// unlock Flash Key Register, so we can write to the Flash Write/Erase protection registers
		IO(FLASH_PROT) = 0;				// disable protection on all 8x16KB blocks in the flash
		enableFlashKeyRegister();	// will need to unlock again after previous write to the flash protection register
		IO(FLASH_FDIV) = 0x5F;			// Ceiling(18Mhz * 5,1us) = 95, or 0x5F
	
		for(counter = 0; counter < FLASHPAGES; counter++) {
			IO(FLASH_PAGE) = counter;
			IO(FLASH_PGCTL) = 0x02;			// Page erase bit enable, start erase
            while(IO(FLASH_PGCTL) & 0x02);  // wait for completion of erase
		}
        outstring("\r\n");
				
		// determine number of pages to write
		pagemax = filesize/PAGESIZE;
		if(filesize%PAGESIZE) {// last page has less than PAGESIZE bytes 
			pagemax += 1;
			lastpagebytes = filesize%PAGESIZE;			
		}
		else lastpagebytes = PAGESIZE; // normal last page
		
		// write out each page to flash
		for(counter = 0; counter < pagemax; counter++) {
			sprintf(message,"\rWriting flash page %03d/%03d", counter+1, pagemax);
            outstring(message);

			if(counter == (pagemax - 1)) // last page to write - might need to write less than PAGESIZE
				fastmemcpy(addressto,addressfrom,lastpagebytes);				
			else 
				fastmemcpy(addressto,addressfrom,PAGESIZE);
		
			addressto += PAGESIZE;
			addressfrom += PAGESIZE;
		}
		// lock the flash before WARM reset
		enableFlashKeyRegister();	// unlock Flash Key Register, so we can write to the Flash Write/Erase protection registers
		IO(FLASH_PROT) = 0xff;			// enable protection on all 8x16KB blocks in the flash
		
		outstring("\r\nChecking CRC... ");

		crc32_initialize();
		crc32(FLASHSTART, filesize);
		crcresult = crc32_finalize();
		if(crcresult == moscrc) {
			outstring("OK\r\n");
			success = true;
		}
		else {
			outstring("ERROR\r\n");
		}
		attempt++;
	}
	outstring("\r\n");
    if (structured) flashproof_finish_mos(filesize, crcresult, success ? 0 : 2);
	return success;
}

void echoVDP(uint8_t value) {
    // Disable flowcontrol
    putch(23);
    putch(0);
    putch(0xF9);
    putch(0x01);
    putch(0x01);
    // Request general Poll
	putch(23);
	putch(0);
	putch(0x80);
	putch(value);

    #if defined(DEBUG) && (DEBUG == 1)
        IO(PC_DR) = IO(PC_DR) | 0x02; // set bit position 1
        delayms(150);
        IO(PC_DR) = IO(PC_DR) & (0x01); // everything off, except bit 0
    #endif

    // Get screen dimensions
    putch(23);
    putch(0);
    putch(0x86);
    // Wait a while before sending the next echo
    delayms(150);
}

int getCommand(const char *command) {
	if(memcmp(command, "all\0", 4) == 0) return CMDALL;
	if(memcmp(command, "mos\0", 4) == 0) return CMDMOS;
	if(memcmp(command, "vdp\0", 4) == 0) return CMDVDP;
	if(memcmp(command, "batch\0", 6) == 0) return CMDBATCH;
	if(memcmp(command, "-f\0", 3) == 0) return CMDFORCE;
	if(memcmp(command, "force\0", 6) == 0) return CMDFORCE;
	if(memcmp(command, "-force\0", 7) == 0) return CMDFORCE;
	return CMDUNKNOWN;
}

bool parseCommands(int argc, char *argv[]) {
	int argcounter;
	int command;

	argcounter = 1;
	while(argcounter < argc) {
		command = getCommand(argv[argcounter]);
		switch(command) {
			case CMDUNKNOWN:
				return false;
				break;
			case CMDALL:
				if(flashmos || flashvdp) return false;
				strcpy(mosfilename, DEFAULT_MOSFIRMWARE);
				strcpy(vdpfilename, DEFAULT_VDPFIRMWARE);
				flashmos = true;
				flashvdp = true;
				break;
			case CMDMOS:
				if(flashmos) return false;
				if((argc > (argcounter+1)) && (getCommand(argv[argcounter + 1]) == CMDUNKNOWN)) {
					strcpy(mosfilename, argv[argcounter + 1]);
					argcounter++;
				}
				else {
					strcpy(mosfilename, DEFAULT_MOSFIRMWARE);
				}
				flashmos = true;
				break;
			case CMDVDP:
				if(flashvdp) return false;
				if((argc > (argcounter+1)) && (getCommand(argv[argcounter + 1]) == CMDUNKNOWN)) {
					strcpy(vdpfilename, argv[argcounter + 1]);
					argcounter++;
				}
				else {
					strcpy(vdpfilename, DEFAULT_VDPFIRMWARE);
				}
				flashvdp = true;
				break;
			case CMDBATCH:
				if(optbatch) return false;
				optbatch = true;
				optforce = true;
				strcpy(mosfilename, DEFAULT_MOSFIRMWARE);
				strcpy(vdpfilename, DEFAULT_VDPFIRMWARE);
				flashmos = true;
				flashvdp = true;
				break;
			case CMDFORCE:
				if(optforce && !optbatch) return false;
				optforce = true;
				break;
		}
		argcounter++;
	}
	return (flashvdp || flashmos);
}

bool openFiles(void) {
	bool filesexist = true;

    mosfilehandle = NULL;
    vdpfilehandle = NULL;
    
	if(flashmos) {
		mosfilehandle = fopen(mosfilename, "rb");
		if(!mosfilehandle) {
			sprintf(message,"Error opening MOS firmware \"%s\"\n\r",mosfilename);
            outstring(message);
			filesexist = false;
		}
	}
	if(flashvdp) {
		vdpfilehandle = fopen(vdpfilename, "rb");
		if(!vdpfilehandle) {
			sprintf(message,"Error opening VDP firmware \"%s\"\n\r",vdpfilename);
            outstring(message);
			filesexist = false;
            if(mosfilehandle) fclose(mosfilehandle);
		}
	}
	return filesexist;
}

bool validFirmwareFiles(void) {
	FILE* file;
	uint24_t filesize;
	uint8_t buffer[ESP32_MAGICLENGTH + ESP32_MAGICSTART];
	bool validfirmware = true;

	if(flashmos) {
        fseek(mosfilehandle, 0, SEEK_SET);
		fread((char *)BUFFER1, 1, MOS_MAGICLENGTH, mosfilehandle);
		if(!containsMosHeader((uint8_t *)BUFFER1)) {
			sprintf(message,"\"%s\" does not contain valid MOS ez80 startup code\r\n", mosfilename);
            outstring(message);
			validfirmware = false;
		}
		filesize = getFileSize(mosfilehandle->fhandle);
		if(filesize > FLASHSIZE) {
			sprintf(message,"\"%s\" too large for 128KB embedded flash\r\n", mosfilename);
            outstring(message);
			validfirmware = false;
		}
        fseek(mosfilehandle, 0, SEEK_SET);
	}
	if(flashvdp) {
        fseek(vdpfilehandle, 0, SEEK_SET);
		fread((char *)buffer, 1, ESP32_MAGICLENGTH + ESP32_MAGICSTART, vdpfilehandle);
		if(!containsESP32Header(buffer)) {
			sprintf(message,"\"%s\" does not contain valid ESP32 code\r\n", vdpfilename);
            outstring(message);
			validfirmware = false;
		}
        fseek(vdpfilehandle, 0, SEEK_SET);
	}
	return validfirmware;
}

void showCRC32(void) {
	if(flashmos) {sprintf(message,"MOS CRC 0x%08lX\r\n", moscrc); outstring(message);}
	if(flashvdp) {sprintf(message,"VDP CRC 0x%08lX\r\n", vdpcrc); outstring(message);}
	outstring("\r\n");
}

void calculateCRC32(void) {
	uint24_t bytesread;
	char* ptr;

	moscrc = 0;
	vdpcrc = 0;

	outstring("Calculating CRC");

	if(flashmos) {
        fseek(mosfilehandle, 0, SEEK_SET);
		ptr = (char*)BUFFER1;
		crc32_initialize();
		
		// Read file to memory
		while((bytesread = fread(ptr, 1, BLOCKSIZE, mosfilehandle)) > 0) {
			crc32(ptr, bytesread);
			ptr += bytesread;
			putch('.');
		}		
		moscrc = crc32_finalize();
        fseek(mosfilehandle, 0, SEEK_SET);
	}
	if(flashvdp) {
        fseek(vdpfilehandle, 0, SEEK_SET);
		crc32_initialize();
        while((bytesread = fread((char *)BUFFER1, 1, BLOCKSIZE, vdpfilehandle)) > 0) {
            crc32((char *)BUFFER1, bytesread);
            putch('.');
        }
		vdpcrc = crc32_finalize();
        fseek(vdpfilehandle, 0, SEEK_SET);
	}
	outstring("\r\n\r\n");
}

static bool script_uint32(const char *text, uint32_t *value)
{
    if (strlen(text) != 8) return false;
    *value = 0;
    for (unsigned i = 0; i < 8; ++i) {
        unsigned digit = (unsigned char)text[i];
        if (digit >= '0' && digit <= '9') digit -= '0';
        else if (digit >= 'a' && digit <= 'f') digit -= 'a' - 10;
        else return false;
        *value = (*value << 4) | digit;
    }
    return true;
}

static bool script_slot(const char *text, uint8_t *slot)
{
    if (strlen(text) != 1 || (text[0] != '0' && text[0] != '1')) return false;
    *slot = text[0] - '0';
    return true;
}

static bool script_input(FILE *file, bool mos, uint32_t bytes, uint32_t *digest)
{
    char *buffer = (char *)BUFFER1;
    uint24_t header = mos ? MOS_MAGICLENGTH : ESP32_MAGICLENGTH + ESP32_MAGICSTART;
    if (bytes < header || getFileSize(file->fhandle) != bytes) return false;

    crc32_initialize();
    for (uint32_t offset = 0; offset < bytes;) {
        uint24_t count = bytes - offset > BLOCKSIZE ? BLOCKSIZE : bytes - offset;
        if (fread(buffer, 1, count, file) != count) return false;
        if (!offset && !(mos ? containsMosHeader((uint8_t *)buffer)
                             : containsESP32Header((uint8_t *)buffer))) return false;
        crc32(buffer, count);
        if (mos) buffer += count;
        offset += count;
    }
    *digest = crc32_finalize();
    return mos || !fseek(file, 0, SEEK_SET);
}

static int scripted_write(int argc, char **argv)
{
    uint32_t bytes, expected, observed = 0;
    uint8_t slot = 0;
    if (argc < 7) return EXIT_INVALIDPARAMETER;
    bool mos = !strcmp(argv[3], "mos");
    if ((mos && argc != 7) || (!mos && (argc != 8 || strcmp(argv[3], "vdp") ||
                                     !script_slot(argv[7], &slot))) ||
        !script_uint32(argv[5], &bytes) || !script_uint32(argv[6], &expected) ||
        (mos ? bytes != FLASHSIZE : (!bytes || bytes > 0x140000)) ||
        !flashproof_begin(argv[2], false))
        return EXIT_INVALIDPARAMETER;

    FILE *file = fopen(argv[4], "rb");
    uint8_t error = !file ? 3 : (!script_input(file, mos, bytes, &observed) ? 4 :
                                (observed != expected ? 1 : 0));
    if (error) {
        if (file) fclose(file);
        if (mos) {
            flashproof_end();
            flashproof_finish_mos(bytes, observed, error);
        } else {
            flashproof_vdp_error(0xff00 | error);
            flashproof_end();
        }
        return EXIT_INVALIDPARAMETER;
    }
    if (mos) {
        fclose(file);
        if (!flashproof_end()) {
            flashproof_finish_mos(bytes, observed, 5);
            return EXIT_INVALIDPARAMETER;
        }
        structured = true;
        moscrc = observed;
        prepared_mos_bytes = bytes;
        update_mos(argv[4]);
        // update_mos issued its RAM-resident receipt. MOS may have been replaced.
        while (1) {}
    }

    bool success = false;
    if (flashproof_host_capability()) {
        vdp_ota_unlock();
        if (flashproof_host_arm(slot, bytes)) {
            startVDPupdate(file->fhandle, bytes);
            success = flashproof_host_finish(slot);
        }
    } else {
        flashproof_vdp_error(0xfffd);
    }
    fclose(file);
    return flashproof_end() && success ? 0 : EXIT_INVALIDPARAMETER;
}

static int scripted_select(int argc, char **argv)
{
    uint32_t bytes;
    uint8_t slot;
    if (argc != 6 || !script_slot(argv[3], &slot) || !script_uint32(argv[4], &bytes) ||
        !bytes || bytes > 0x140000 || !flashproof_begin(argv[2], false))
        return EXIT_INVALIDPARAMETER;
    bool success = false;
    if (flashproof_host_capability()) {
        success = flashproof_host_select(slot, bytes, argv[5]);
    } else {
        flashproof_vdp_error(0xfffd);
    }
    return flashproof_end() && success ? 0 : EXIT_INVALIDPARAMETER;
}

static int scripted_stock_switch(int argc)
{
    if (argc != 2) return EXIT_INVALIDPARAMETER;
    static const char unlock[] = "\x17\0\xa1\0unlock";
    static const char select_other[] = "\x17\0\xa1\x02";
    flashproof_paint_stack();
    mos_puts(unlock, sizeof unlock - 1, 0);
    flashproof_switch_stack();
    mos_puts(select_other, sizeof select_other - 1, 0);
    return 0;
}

int main(int argc, char * argv[]) {
    if (argc > 1 && (!strcmp(argv[1], "script-write") || !strcmp(argv[1], "script-select")))
        flashproof_paint_stack();
    if (argc > 1 && !strcmp(argv[1], "script-write")) return scripted_write(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "script-select")) return scripted_select(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "script-switch")) return scripted_stock_switch(argc);
    if (argc > 1 && (!strcmp(argv[1], "vdp-stage") ||
            !strcmp(argv[1], "vdp-status") || !strcmp(argv[1], "vdp-activate")))
        return verified_ota(argc, argv);

    if (argc == 4 && !strcmp(argv[1], "proof")) {
        if (!flashproof_begin(argv[2], true)) return EXIT_INVALIDPARAMETER;
        bool result = flashproof_snapshot(argv[3]);
        result = flashproof_end() && result;
        return result ? 0 : EXIT_INVALIDPARAMETER;
    }
    if (argc > 1 && !strcmp(argv[1], "record")) {
        if (argc != 5 || (strcmp(argv[3], "vdp") && strcmp(argv[3], "mos")) ||
            getCommand(argv[4]) != CMDUNKNOWN || strlen(argv[4]) >= sizeof vdpfilename)
            return EXIT_INVALIDPARAMETER;
        if (!flashproof_begin(argv[2], !strcmp(argv[3], "vdp")))
            return EXIT_INVALIDPARAMETER;
        structured = true;
        argc -= 2;
        argv += 2;
    }

    SYSVAR *sysvars = (SYSVAR *)mos_sysvars();
	uint16_t tmp = 0;

    // DEBUG PortC pin option
    #if defined(DEBUG) && (DEBUG == 1) // Set all PortC pins to output && to 0
        IO(PC_DDR) = 0;
        IO(PC_DR) = 0;
    #endif

	// All checks
	if(argc == 1) {
		usage();
		return 0;
	}
	if(!parseCommands(argc, argv)) {
		usage();
        flashproof_end();
		return EXIT_INVALIDPARAMETER;
	}

	if(!openFiles()) {
        flashproof_end();
        return EXIT_FILENOTFOUND;
    }
	if(!validFirmwareFiles()) {
        flashproof_end();
		return EXIT_INVALIDPARAMETER;
	}

	putch(12);
	print_version();
	calculateCRC32();
    if (structured) {
        uint24_t size = getFileSize((flashvdp ? vdpfilehandle : mosfilehandle)->fhandle);
        if ((!flashvdp && size != FLASHSIZE) ||
            !flashproof_ready(flashvdp, size, flashvdp ? vdpcrc : moscrc)) {
            flashproof_end();
            return EXIT_INVALIDPARAMETER;
        }
    }
	// Skip showing CRC32 and user input when 'silent' is requested
	if(!optforce) {
		putch(12);
		print_version();
		showCRC32();
		if(!getResponse()) {
            flashproof_end();
            return 0;
        }
	}
	if(optbatch) beep(1);

	if(flashvdp) {
		if(!structured) {
			while(sysvars->scrHeight == 0); // wait for 1st feedback from VDP
			tmp = sysvars->scrHeight;
			sysvars->scrHeight = 0;
		}
        
        #if defined(DEBUG) && (DEBUG == 1) // Start update indicator, set PortC bit 0 to 1
            IO(PC_DR) = 1;
        #endif

		bool sent = update_vdp();
        if (structured) {
            bool completed = sent ? flashproof_finish_vdp() : flashproof_vdp_error(0xfffe);
            completed = flashproof_end() && completed;
            fclose(vdpfilehandle);
            return completed ? 0 : EXIT_INVALIDPARAMETER;
        }
		if(sent) {
			while(sysvars->scrHeight == 0) {
                echoVDP(1);
            };
			if(optbatch) beep(2);
		}
		else {
			if(!optforce && flashmos) {
				askEscapeToContinue();
				sysvars->scrHeight = tmp;
			}
		}
	    fclose(vdpfilehandle);

        #if defined(DEBUG) && (DEBUG == 1) // Stop update indicator (VDP is responsive), set PortC bit 0 to 0
            IO(PC_DR) = 0;
        #endif
	}

	if(flashmos) {
        // Release the foreground lease while the production ROM can still
        // service it. The writer and its UART0 receipt then run from RAM.
        if (structured && !flashproof_end()) {
            fclose(mosfilehandle);
            return EXIT_INVALIDPARAMETER;
        }
		bool written = update_mos(mosfilename);
        if (structured) {
            // The Pi captures the passive USB receipt before requesting reset.
            while (1) {}
        }
		if(written) {
			outstring("\r\nDone\r\n\r\n");
			if(optbatch) {
				outstring("Press reset button");
				beep(3);
				while(1); // don't repeatedly run this command batched (autoexec.txt)
			}
			else {
				outstring("System reset in ");
				for(int n = 3; n > 0; n--) {
					sprintf(message,"%d...", n);
                    outstring(message);
					delayms(1000);
				}
				reset();
			}
		}
		else {
			outstring("\r\nMultiple errors occured during flash write.\r\n");
			outstring("Bare-metal recovery required.\r\n");
			while(1); // No live MOS to return to
		}
	}
	return 0;
}

