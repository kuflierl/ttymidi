/*

This file is part of ttymidi.

Copyright (c) 2009-2021 Thiago Teixeira, Jari Suominen

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

*/

#include <alsa/asoundlib.h>
#include <argp.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
// Linux-specific
#include <asm/ioctls.h>
#include <sys/ioctl.h>
#include <linux/serial.h>

#define FALSE 0
#define TRUE 1

#define MAX_DEV_STR_LEN 32
#define MAX_MSG_SIZE 1024

int run;
int serial;
int port_out_id;

/* --------------------------------------------------------------------- */
// Program options

static struct argp_option options[] = {
	{"serialdevice", 's', "DEV", 0,
	 "Serial device to use. Default = /dev/ttyUSB0"},
	{"baudrate", 'b', "BAUD", 0,
	 "Serial port baud rate. Default = 115200"},
	{"verbose", 'v', 0, 0, "For debugging: Produce verbose output"},
	{"printonly", 'p', 0, 0,
	 "Super debugging: Print values read from serial -- and do nothing else"},
	{"quiet", 'q', 0, 0,
	 "Don't produce any output, even when the print command is sent"},
	{"name", 'n', "NAME", 0,
	 "Name of the ALSA MIDI client. Default = ttymidi"},
	{0}};

typedef struct _arguments
{
	int silent, verbose, printonly;
	char serialdevice[MAX_DEV_STR_LEN];
	int baudrate;
	int alt_baudrate;
	char name[MAX_DEV_STR_LEN];
} arguments_t;

static error_t parse_opt(int key, char *arg, struct argp_state *state)
{
	/* Get the input argument from argp_parse, which we
	 know is a pointer to our arguments structure. */
	arguments_t *arguments = state->input;
	int baud_temp;

	switch (key)
	{
	case 'p':
		arguments->printonly = 1;
		break;
	case 'q':
		arguments->silent = 1;
		break;
	case 'v':
		arguments->verbose = 1;
		break;
	case 's':
		if (arg == NULL)
			break;
		strncpy(arguments->serialdevice, arg, MAX_DEV_STR_LEN);
		break;
	case 'n':
		if (arg == NULL)
			break;
		strncpy(arguments->name, arg, MAX_DEV_STR_LEN);
		break;
	case 'b':
		if (arg == NULL)
			break;
		baud_temp = strtol(arg, NULL, 0);
		if (baud_temp != EINVAL && baud_temp != ERANGE)
			switch (baud_temp)
			{
			case 1200:
				arguments->baudrate = B1200;
				arguments->alt_baudrate = 0;
				break;
			case 2400:
				arguments->baudrate = B2400;
				arguments->alt_baudrate = 0;
				break;
			case 4800:
				arguments->baudrate = B4800;
				arguments->alt_baudrate = 0;
				break;
			case 9600:
				arguments->baudrate = B9600;
				arguments->alt_baudrate = 0;
				break;
			case 19200:
				arguments->baudrate = B19200;
				arguments->alt_baudrate = 0;
				break;
			case 38400:
				arguments->baudrate = B38400;
				arguments->alt_baudrate = 0;
				break;
			case 57600:
				arguments->baudrate = B57600;
				arguments->alt_baudrate = 0;
				break;
			case 115200:
				arguments->baudrate = B115200;
				arguments->alt_baudrate = 0;
				break;
			case 31250:
				arguments->baudrate = B38400;
				arguments->alt_baudrate = 31250;
				break;
			default:
				printf("Baud rate %i is not supported.\n", baud_temp);
				exit(1);
			}

	case ARGP_KEY_ARG:
	case ARGP_KEY_END:
		break;

	default:
		return ARGP_ERR_UNKNOWN;
	}

	return 0;
}

void arg_set_defaults(arguments_t *arguments)
{
	char *serialdevice_temp = "/dev/ttyUSB0";
	arguments->printonly = 0;
	arguments->silent = 0;
	arguments->verbose = 0;
	arguments->baudrate = B115200;
	char *name_tmp = (char *)"ttymidi";
	strncpy(arguments->serialdevice, serialdevice_temp, MAX_DEV_STR_LEN);
	strncpy(arguments->name, name_tmp, MAX_DEV_STR_LEN);
}

const char *argp_program_version = "ttymidi 0.62";
static char doc[] =
	"ttymidi - Connect serial port devices to ALSA MIDI programs.";
static struct argp argp = {options, parse_opt, 0, doc};
arguments_t arguments;

void exit_cli(int sig)
{
	run = FALSE;
	if (arguments.printonly)
		printf("\n");
	if (!arguments.silent && arguments.verbose)
		printf("\rttymidi is closing. ");
}

int dataBits(unsigned char status)
{
	switch (status & 0xF0)
	{
	case 0x80: // note off
	case 0x90: // note on
	case 0xA0: // key pressure
	case 0xB0: // cc
	case 0xE0: // pitch bend
		return 2;
		break;
	case 0xC0: // program change
	case 0xD0: // channel pressure
		return 1;
		break;
	case 0xF0:
		switch (status)
		{
		case 0xF1:
		case 0xF3:
			return 1;
			break;
		case 0xF2:
			return 2;
			break;
		case 0xF6:
		case 0xF8:
		case 0xFA:
		case 0xFB:
		case 0xFC:
		case 0xFE:
		case 0xFF:
			return 0;
			break;
		}

		break;
	}
	return -1; // if here, unsupported status byte. Or data byte.
}

/* --------------------------------------------------------------------- */
// MIDI stuff

int open_seq(snd_seq_t **seq)
{
	int port_out_id,
		port_in_id; // actually port_in_id is not needed nor used anywhere

	if (snd_seq_open(seq, "default", SND_SEQ_OPEN_DUPLEX, 0) < 0)
	{
		fprintf(stderr, "Error opening ALSA sequencer.\n");
		exit(1);
	}

	snd_seq_set_client_name(*seq, arguments.name);

	if ((port_out_id = snd_seq_create_simple_port(
			 *seq, "MIDI out",
			 SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
			 SND_SEQ_PORT_TYPE_APPLICATION)) < 0)
	{
		fprintf(stderr, "Error creating sequencer port.\n");
	}

	if ((port_in_id = snd_seq_create_simple_port(
			 *seq, "MIDI in",
			 SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
			 SND_SEQ_PORT_TYPE_APPLICATION)) < 0)
	{
		fprintf(stderr, "Error creating sequencer port.\n");
	}

	return port_out_id;
}

void parse_midi_command(snd_seq_t *seq, int port_out_id, unsigned char *buf)
{
	/*
	 MIDI COMMANDS
	 -------------------------------------------------------------------
	 name                 status      param 1          param 2
	 -------------------------------------------------------------------
	 note off             0x80+C       key #            velocity
	 note on              0x90+C       key #            velocity
	 poly key pressure    0xA0+C       key #            pressure value
	 control change       0xB0+C       control #        control value
	 program change       0xC0+C       program #        --
	 mono key pressure    0xD0+C       pressure value   --
	 pitch bend           0xE0+C       range (LSB)      range (MSB)
	 system               0xF0+C       manufacturer     model
	 -------------------------------------------------------------------
	 C is the channel number, from 0 to 15;
	 -------------------------------------------------------------------
	 source:
	 http://ftp.ec.vanderbilt.edu/computermusic/musc216site/MIDI.Commands.html

	 In this program the pitch bend range will be transmitter as
	 one single 8-bit number. So the end result is that MIDI commands
	 will be transmitted as 3 bytes, starting with the operation byte:

	 buf[0] --> operation/channel
	 buf[1] --> param1
	 buf[2] --> param2 (param2 not transmitted on program change or key press)
	*/

	snd_seq_event_t ev;
	snd_seq_ev_clear(&ev);
	snd_seq_ev_set_direct(&ev);
	snd_seq_ev_set_source(&ev, port_out_id);
	snd_seq_ev_set_subs(&ev);

	unsigned int operation, channel, param1, param2;

	operation = buf[0] & 0xF0;
	channel = buf[0] & 0x0F;
	param1 = buf[1];
	param2 = buf[2];

	switch (operation)
	{
	case 0x80:
		if (!arguments.silent && arguments.verbose)
			printf("Serial\t%02x %02x %02x\tNote off\t\t%02u %03u %03u\n",
				   buf[0], buf[1], buf[2], channel, param1, param2);
		snd_seq_ev_set_noteoff(&ev, channel, param1, param2);
		break;

	case 0x90:
		if (!arguments.silent && arguments.verbose)
			printf("Serial\t%02x %02x %02x\tNote on\t\t\t%02u %03u %03u\n",
				   buf[0], buf[1], buf[2], channel, param1, param2);
		snd_seq_ev_set_noteon(&ev, channel, param1, param2);
		break;

	case 0xA0:
		if (!arguments.silent && arguments.verbose)
			printf("Serial\t%02x %02x %02x\tPolyphonic pressure\t%02u %03u %03u\n",
				   buf[0], buf[1], buf[2], channel, param1, param2);
		snd_seq_ev_set_keypress(&ev, channel, param1, param2);
		break;

	case 0xB0:
		if (!arguments.silent && arguments.verbose)
			printf("Serial\t%02x %02x %02x\tController change\t%02u %03u %03u\n",
				   buf[0], buf[1], buf[2], channel, param1, param2);
		snd_seq_ev_set_controller(&ev, channel, param1, param2);
		break;

	case 0xC0:
		if (!arguments.silent && arguments.verbose)
			printf("Serial\t%02x %02x\t\tProgram change\t\t%02u %03u\n",
				   buf[0], buf[1], channel, param1);
		snd_seq_ev_set_pgmchange(&ev, channel, param1);
		break;

	case 0xD0:
		if (!arguments.silent && arguments.verbose)
			printf("Serial\t%02x %02x\t\tChannel pressure\t%02u %03u\n",
				   buf[0], buf[1], channel, param1);
		snd_seq_ev_set_chanpress(&ev, channel, param1);
		break;

	case 0xE0:
		param1 = (param1 & 0x7F) + ((param2 & 0x7F) << 7);
		if (!arguments.silent && arguments.verbose)
			printf("Serial\t%02x %02x %02x\tPitch bend\t\t%02u %05i\n",
				   buf[0], buf[1], buf[2], channel, param1);
		snd_seq_ev_set_pitchbend(
			&ev, channel,
			param1 - 8192); // in alsa MIDI we want signed int
		break;

	case 0xF0:
		switch (buf[0])
		{
			/* System messages */

			/* SysEx not implemented yet! */

		case 0xF1:
			(&ev)->type = SND_SEQ_EVENT_QFRAME;
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x %02x\t\tMTC Quarter Frame\t%01u %02u\n",
					   buf[0], buf[1], (param1 & 0x70) >> 4,
					   param1 & 0x0F);
			ev.data.control.value = param1;
			break;

		case 0xF2:
			param1 = (param1 & 0x7F) + ((param2 & 0x7F) << 7);
			(&ev)->type = SND_SEQ_EVENT_SONGPOS;
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x %02x %02x\tSong Position\t\t%05i\n",
					   buf[0], buf[1], buf[2], param1);
			ev.data.control.value = param1;
			break;

		case 0xF3:
			(&ev)->type = SND_SEQ_EVENT_SONGSEL;
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x %02x\t\tSong Select\t\t%03u\n",
					   buf[0], buf[1], param1);
			ev.data.control.value = param1;
			break;
		case 0xF6:
			(&ev)->type = SND_SEQ_EVENT_TUNE_REQUEST;
			snd_seq_ev_set_fixed(&ev);
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x\t\tTune Request\n",
					   buf[0]);
			break;

			/* Realtime messages */

		case 0xF8:
			(&ev)->type = SND_SEQ_EVENT_CLOCK;
			snd_seq_ev_set_fixed(&ev);
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x\t\tClock\n", buf[0]);
			break;

		case 0xFA:
			(&ev)->type = SND_SEQ_EVENT_START;
			snd_seq_ev_set_fixed(&ev);
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x\t\tStart\n", buf[0]);
			break;

		case 0xFB:
			(&ev)->type = SND_SEQ_EVENT_CONTINUE;
			snd_seq_ev_set_fixed(&ev);
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x\t\tContinue\n", buf[0]);
			break;

		case 0xFC:
			(&ev)->type = SND_SEQ_EVENT_STOP;
			snd_seq_ev_set_fixed(&ev);
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x\t\tStop\n", buf[0]);
			break;

		case 0xFE:
			(&ev)->type = SND_SEQ_EVENT_SENSING;
			snd_seq_ev_set_fixed(&ev);
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x\t\tActive Sensing\n",
					   buf[0]);
			break;

		case 0xFF:
			(&ev)->type = SND_SEQ_EVENT_RESET;
			snd_seq_ev_set_fixed(&ev);
			if (!arguments.silent && arguments.verbose)
				printf("Serial\t%02x\t\tSystem Reset\n",
					   buf[0]);
			break;
		}
		break;

	default:
		if (!arguments.silent)
			printf("0x%x Unknown MIDI cmd   %03u %03u %03u\n",
				   operation, channel, param1, param2);
		break;
	}

	snd_seq_event_output_direct(seq, &ev);
	snd_seq_drain_output(seq);
}

void write_midi_action_to_serial_port(snd_seq_t *seq_handle)
{
	snd_seq_event_t *ev;
	unsigned char bytes[] = {0x00, 0x00, 0xFF};

	do
	{

		if (snd_seq_event_input(seq_handle, &ev) > 0)
		{

			switch (ev->type)
			{
			case SND_SEQ_EVENT_NOTEOFF:
				bytes[0] = 0x80 + ev->data.control.channel;
				bytes[1] = ev->data.note.note;
				bytes[2] = ev->data.note.velocity;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x %02x\tNote off\t\t%02u %03u %03u\n",
						   bytes[0], bytes[1], bytes[2],
						   ev->data.control.channel,
						   ev->data.note.note,
						   ev->data.note.velocity);
				break;

			case SND_SEQ_EVENT_NOTEON:
				bytes[0] = 0x90 + ev->data.control.channel;
				bytes[1] = ev->data.note.note;
				bytes[2] = ev->data.note.velocity;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x %02x\tNote on\t\t\t%02u %03u %03u\n",
						   bytes[0], bytes[1], bytes[2],
						   ev->data.control.channel,
						   ev->data.note.note,
						   ev->data.note.velocity);
				break;

			case SND_SEQ_EVENT_KEYPRESS:
				bytes[0] = 0xA0 + ev->data.control.channel;
				bytes[1] = ev->data.note.note;
				bytes[2] = ev->data.note.velocity;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x %02x\tPolyphonic pressure\t%02u %03u %03u\n",
						   bytes[0], bytes[1], bytes[2],
						   ev->data.control.channel,
						   ev->data.note.note,
						   ev->data.note.velocity);
				break;

			case SND_SEQ_EVENT_CONTROLLER:
				bytes[0] = 0xB0 + ev->data.control.channel;
				bytes[1] = ev->data.control.param;
				bytes[2] = ev->data.control.value;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x %02x\tController change\t%02u %03u %03u\n",
						   bytes[0], bytes[1], bytes[2],
						   ev->data.control.channel,
						   ev->data.control.param,
						   ev->data.control.value);
				break;

			case SND_SEQ_EVENT_PGMCHANGE:
				bytes[0] = 0xC0 + ev->data.control.channel;
				bytes[1] = ev->data.control.value;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x\t\tProgram Change\t\t%02u %03u\n",
						   bytes[0], bytes[1],
						   ev->data.control.channel,
						   ev->data.control.value);
				break;

			case SND_SEQ_EVENT_CHANPRESS:
				bytes[0] = 0xD0 + ev->data.control.channel;
				bytes[1] = ev->data.control.value;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x\t\tChannel pressure\t%02u %03u\n",
						   bytes[0], bytes[1],
						   ev->data.control.channel,
						   ev->data.control.value);
				break;

			case SND_SEQ_EVENT_PITCHBEND:
				bytes[0] = 0xE0 + ev->data.control.channel;
				ev->data.control.value += 8192;
				bytes[1] = (int)ev->data.control.value & 0x7F;
				bytes[2] = (int)ev->data.control.value >> 7;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x %02x\tPitch bend\t\t%02u %05i\n",
						   bytes[0], bytes[1], bytes[2],
						   ev->data.control.channel,
						   ev->data.control.value);
				break;

				/* System messages */

			case SND_SEQ_EVENT_QFRAME:
				bytes[0] = 0xF1;
				bytes[1] = (int)ev->data.control.value;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x\t\tMTC Quarter Frame\t%01u %02u\n",
						   bytes[0], bytes[1],
						   (ev->data.control.value & 0x70) >> 4,
						   ev->data.control.value & 0x0F);
				break;

			case SND_SEQ_EVENT_SONGPOS:
				bytes[0] = 0xF2;
				bytes[1] = (int)ev->data.control.value & 0x7F;
				bytes[2] = (int)ev->data.control.value >> 7;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x %02x\tSong Position\t\t%05i\n",
						   bytes[0], bytes[1], bytes[2],
						   ev->data.control.value);
				break;

			case SND_SEQ_EVENT_SONGSEL:
				bytes[0] = 0xF3;
				bytes[1] = (int)ev->data.control.value;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x %02x\t\tSong Select\t\t%03u\n",
						   bytes[0], bytes[1],
						   ev->data.control.value);
				break;

			case SND_SEQ_EVENT_TUNE_REQUEST:
				bytes[0] = 0xF6;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x\t\tTune Request\n",
						   bytes[0]);
				break;

				/* Realtime messages */

			case SND_SEQ_EVENT_CLOCK:
				bytes[0] = 0xF8;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x\t\tClock\n", bytes[0]);
				break;

			case SND_SEQ_EVENT_START:
				bytes[0] = 0xFA;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x\t\tStart\n", bytes[0]);
				break;

			case SND_SEQ_EVENT_CONTINUE:
				bytes[0] = 0xFB;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x\t\tContinue\n", bytes[0]);
				break;

			case SND_SEQ_EVENT_STOP:
				bytes[0] = 0xFC;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x\t\tStop\n", bytes[0]);
				break;

			case SND_SEQ_EVENT_SENSING:
				bytes[0] = 0xFE;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x\t\tActive Sensing\n",
						   bytes[0]);
				break;

			case SND_SEQ_EVENT_RESET:
				bytes[0] = 0xFF;
				if (!arguments.silent && arguments.verbose)
					printf("ALSA\t%02x\t\tSystem Reset\n",
						   bytes[0]);
				break;

			default:
				if (!arguments.silent)
				{
					printf("ALSA\t\t\tUnsupported message\t%i\n", ev->type);
					break;
				}
			}

			snd_seq_free_event(ev);

			bytes[1] = (bytes[1] & 0x7F);

			int r = 0;

			switch (ev->type)
			{
			case SND_SEQ_EVENT_TUNE_REQUEST:
			case SND_SEQ_EVENT_CLOCK:
			case SND_SEQ_EVENT_START:
			case SND_SEQ_EVENT_CONTINUE:
			case SND_SEQ_EVENT_STOP:
			case SND_SEQ_EVENT_SENSING:
			case SND_SEQ_EVENT_RESET:
				write(serial, bytes, 1);
				break;
			case SND_SEQ_EVENT_PGMCHANGE:
			case SND_SEQ_EVENT_CHANPRESS:
			case SND_SEQ_EVENT_QFRAME:
			case SND_SEQ_EVENT_SONGSEL:
				write(serial, bytes, 2);
				break;
			case SND_SEQ_EVENT_NOTEOFF:
			case SND_SEQ_EVENT_NOTEON:
			case SND_SEQ_EVENT_KEYPRESS:
			case SND_SEQ_EVENT_CONTROLLER:
			case SND_SEQ_EVENT_PITCHBEND:
			case SND_SEQ_EVENT_SONGPOS:
				bytes[2] = (bytes[2] & 0x7F);
				write(serial, bytes, 3);
				break;
			}
		}
	} while (snd_seq_event_input_pending(seq_handle, 0) > 0);
}

void *read_midi_from_alsa(void *seq)
{
	int npfd;
	struct pollfd *pfd;
	snd_seq_t *seq_handle;

	seq_handle = seq;

	npfd = snd_seq_poll_descriptors_count(seq_handle, POLLIN);
	pfd = (struct pollfd *)alloca(npfd * sizeof(struct pollfd));
	snd_seq_poll_descriptors(seq_handle, pfd, npfd, POLLIN);

	// printf("%lu\n",snd_seq_get_input_buffer_size(seq_handle));

	while (run)
	{
		if (poll(pfd, npfd, 100) > 0)
		{
			write_midi_action_to_serial_port(seq_handle);
		}
	}

	if (!arguments.silent && arguments.verbose)
		printf("ALSA ports closed. ");
}

void *read_midi_from_serial_port(void *seq)
{
	unsigned char buf[3], msg[MAX_MSG_SIZE];
	int i, msglen;
	unsigned char input = 0;

	i = 0;

	while (run)
	{
		read(serial, &input, 1);

		if (arguments.printonly)
		{
			/* Super-debug mode: Only print to screen whatever
				 comes through the serial port. */
			printf("%x\t", (int)input & 0xFF);
			fflush(stdout);
			continue;
		}

		/* http://midi.teragonaudio.com/tech/midispec/run.htm */

		if (input >> 7 != 0)
		{
			/* Status byte received. */

			if (input >= 0xF8)
			{
				/* Realtime category status,
				   can be interspersed with another message. */
				parse_midi_command(seq, port_out_id, &input);
			}
			else
			{
				/* System Common or Voice category status. */
				buf[0] = input;
				i = 1;
			}
		}
		else if (i > 0)
		{
			/* Data byte was received. */
			buf[i] = input;
			i++;
		}

		/* Print comment message (the ones that start with 0xFF 0x00 0x00
	   This is leftovers from early ttyMIDI version and not following MIDI
	   specs. Will comment this out for now and think if it would be somehow
	   implemented without violating MIDI specs. */
		//    if (buf[0] == (char)0xFF && buf[1] == (char)0x00 && buf[2] ==
		//    (char)0x00) {
		//      read(serial, buf, 1);
		//      msglen = buf[0];
		//      if (msglen > MAX_MSG_SIZE - 1)
		//        msglen = MAX_MSG_SIZE - 1;
		//
		//      read(serial, msg, msglen);
		//
		//      if (arguments.silent)
		//        continue;
		//
		//      /* make sure the string ends with a null character */
		//      msg[msglen] = 0;
		//
		//      puts("0xFF Non-MIDI message: ");
		//      puts(msg);
		//      putchar('\n');
		//      fflush(stdout);
		//    }

		if (i > 0)
		{
			int d = dataBits(buf[0]);

			if (d < 0)
			{
				if (!arguments.silent)
				{
					printf("Serial\t%02x\t\tUnsupported MIDI message\n",
						   buf[0]);
				}
				i = 0;
			}
			else if (d < i)
			{
				/* A full (non Realtime) MIDI message received. */
				parse_midi_command(seq, port_out_id, buf);
				if (buf[0] < 0xF0)
				{
					/* Voice category message */
					i = 1; // running status
				}
				else
				{
					/* System common message */
					i = 0; // no running status, new status required
				}
			}
		}
	}
}

/* --------------------------------------------------------------------- */
// Main program

int main(int argc, char **argv)
{
	// arguments arguments;
	struct termios oldtio, newtio;
	struct serial_struct ser_info;
	char *modem_device = "/dev/ttyS0";
	snd_seq_t *seq;

	arg_set_defaults(&arguments);
	argp_parse(&argp, argc, argv, 0, 0, &arguments);

	/*	Open MIDI output port */

	port_out_id = open_seq(&seq);

	/*	Open modem device for reading and not as controlling tty because we
		don't want to get killed if linenoise sends CTRL-C.
	*/

	serial = open(arguments.serialdevice, O_RDWR | O_NOCTTY);

	if (serial < 0)
	{
		perror(arguments.serialdevice);
		exit(-1);
	}

	/* save current serial port settings */
	tcgetattr(serial, &oldtio);

	/* clear struct for new port settings */
	bzero(&newtio, sizeof(newtio));

	/*
		BAUDRATE : Set bps rate. You could also use cfsetispeed and cfsetospeed.
		CRTSCTS  : output hardware flow control (only used if the cable has
		all necessary lines. See sect. 7 of Serial-HOWTO)
		CS8      : 8n1 (8bit, no parity, 1 stopbit)
		CLOCAL   : local connection, no modem contol
		CREAD    : enable receiving characters
	*/
	newtio.c_cflag =
		arguments.baudrate | CS8 | CLOCAL | CREAD; // | CRTSCTS; // removed
	if (arguments.alt_baudrate != 0)
	{
		struct serial_struct sermez;
		if (ioctl(serial, TIOCGSERIAL, &sermez))
			return 0;
		sermez.flags &= ~ASYNC_SPD_MASK;
		sermez.flags |= ASYNC_SPD_CUST;
		sermez.custom_divisor = (sermez.baud_base) / (arguments.alt_baudrate);
		if (ioctl(serial, TIOCSSERIAL, &sermez))
			return 0;
	}

	/*
		IGNPAR  : ignore bytes with parity errors
		ICRNL   : map CR to NL (otherwise a CR input on the other computer
		will not terminate input)
		otherwise make device raw (no other input processing)
	*/
	newtio.c_iflag = IGNPAR;

	/* Raw output */
	newtio.c_oflag = 0;

	/*
		ICANON  : enable canonical input
		disable all echo functionality, and don't send signals to calling program
	*/
	newtio.c_lflag = 0; // non-canonical

	/*	set up: we'll be reading 4 bytes at a time. (?) */
	newtio.c_cc[VTIME] = 0; /* inter-character timer unused */
	newtio.c_cc[VMIN] = 1;	/* blocking read until n character arrives */

	/*	now clean the modem line and activate the settings for the port */
	tcflush(serial, TCIFLUSH);
	tcsetattr(serial, TCSANOW, &newtio);

	/* Linux-specific: enable low latency mode (FTDI "nagling off") */
	//	ioctl(serial, TIOCGSERIAL, &ser_info);
	//	ser_info.flags |= ASYNC_LOW_LATENCY;
	//	ioctl(serial, TIOCSSERIAL, &ser_info);

	if (arguments.printonly)
	{
		printf("Super debug mode: Only printing the signal to screen. Nothing "
			   "else.\n");
	}

	/*	read commands */

	/*	Starting thread that is polling alsa midi in port */
	pthread_t midi_out_thread, midi_in_thread;
	int iret1, iret2;
	run = TRUE;
	iret1 = pthread_create(&midi_out_thread, NULL, read_midi_from_alsa,
						   (void *)seq);

	/*	And also thread for polling serial data. As serial is currently read in
		blocking mode, by this we can enable ctrl+c quiting and avoid zombie
		alsa ports when killing app with ctrl+z */

	iret2 = pthread_create(&midi_in_thread, NULL,
						   read_midi_from_serial_port, (void *)seq);
	signal(SIGINT, exit_cli);
	signal(SIGTERM, exit_cli);

	while (run)
	{
		sleep(100);
	}

	void *status;
	pthread_join(midi_out_thread, &status);

	/* 	restore the old port settings */
	tcsetattr(serial, TCSANOW, &oldtio);
	if (!arguments.silent && arguments.verbose)
		printf("Good bye!\n");

	printf("\r");
	return 0;
}
