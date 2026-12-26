/* SPDX-License-Identifier: MIT */
/* Functions in the ROM of the QCA9377 hw1.1 (target version 0x05020001). See HARDWARE.md for what they do */
rom_printf = 0x915be8;
rom_memset = 0x952f4c;
rom_pool = 0x9125a0;		/* (start, length, pool 0): memory for rom_alloc */
rom_alloc = 0x91268c;		/* (pool, length) */
rom_board = 0x912ab0;		/* the board data */
rom_delay = 0x913b60;		/* (us) */
rom_radio_attach = 0x93f0c0;	/* (board data, MAC address for the result): fills the function tables; 0: failed */
rom_radio_reset = 0x9398c0;	/* (channel, 0, 1, 1) */
rom_power_rates = 0x94c49c;
rom_power_table = 0x94e144;
rom_power_way = 0x94fe50;
rom_power_open_loop = 0x94fe80;
rom_power_temperature = 0x94b2d8;
rom_ops_a = 0x9356a0;		/* parts of the chip specific table that the ROM has itself; (radio) */
rom_ops_b = 0x93ba9c;
rom_ops_c = 0x93bb20;
rom_ops_d = 0x93c4d8;
rom_default_part = 0x938368;	/* for DEFAULT_PART */
rom_memory = 0x914d60;		/* (end of the program): what the program does not need of the 288 KB that both can use becomes data memory, from 0x450000 on */
/* receiving */
rom_ring_setup = 0x9387ac;	/* (ring, array of buffers, how many, words of a buffer, offsets in words (enum part), 8, 0) */
rom_ring_frames = 0x9388d8;	/* (ring, RING_*): which frames go there */
rom_ring_set = 0x938c1c;	/* (ring, index): up to where the buffers are free */
rom_ring_get = 0x938cf0;	/* (ring): where the hardware is */
rom_ring_on = 0x938a70;		/* (ring) */
rom_rings_on = 0x938b88;	/* (1) */
rom_receiver_on = 0x9383d8;
/* interrupts */
rom_irq_attach = 0x91482c;	/* (number, handler, its argument) */
rom_irq_also = 0x914988;		/* (number, bits): which ones are switched off when this one comes and the handler returns 2 */
rom_power_state = 0x941090;	/* 1: MAC, baseband and radio awake, 3: they sleep */
