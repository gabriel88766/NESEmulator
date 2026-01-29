#include "ppu.h"
#include "pallete.h"
#include <cstdio>
#include <cstring>
#include <cassert>
#include <fstream>

void(PPU::*register_action[])() = {
    &PPU::PPUCTRL,
    &PPU::PPUMASK,
    &PPU::PPUSTATUS,
    &PPU::OAMADDR,
    &PPU::OAMDATA,
    &PPU::PPUSCROLL,
    &PPU::PPUADDR,
    &PPU::PPUDATA
};

Color color_pallete[8][64];

void initColorPallete(){
    unsigned char *data = new unsigned char[8*64*3];
    for(int i=0;i<8;i++){
        for(int j=0;j<64;j++){
            color_pallete[i][j] = {__2C02G_pallete[i * 192 + 3 * j], __2C02G_pallete[i * 192 + 3 * j + 1], __2C02G_pallete[i * 192 + 3 * j + 2]};
        }
    }
}

PPU::PPU(){
    initColorPallete();
    powerON();
}

void PPU::connectBus(Bus *bus){
    this->bus = bus;
}

unsigned char PPU::readMemory(unsigned short address){
    is_read = true;
    (this->*register_action[address & 0x7])();
    return retVal;
}

void PPU::setBus(unsigned char value){
    bus_value = value;
    bus_set = bus->cpu->total_cycles;
}

void PPU::writeMemory(unsigned short address, unsigned char value){
    is_read = false;
    this->value = value;
    (this->*register_action[address & 0x7])();
    setBus(value);
}

void PPU::writeOAM(unsigned char value){
    OAM[regs[3]++] = value;
}

//regs functions
void PPU::PPUCTRL(){
    if(is_read) retVal = bus_value;
    else{ 
        if(((regs[0] & 0x80) == 0) && (value & 0x80) && (regs[2] & 0x80)){
            bus->cpu->delay_nmi = true;
        }
        regs[0] = value;
        treg &= 0x73FF;
        treg |= ((value & 3) << 10) & 0xC00;
    }
}   
void PPU::PPUMASK(){
    if(is_read) retVal = bus_value;
    else regs[1] = value;
}
void PPU::PPUSTATUS(){
    if(is_read){
        retVal = regs[2] | (0x1F & bus_value);
        setBus(retVal);
        regs[2] &= 0x7F;
        wreg = 0;
    }else setBus(value);
}
void PPU::OAMADDR(){
    if(is_read) retVal = bus_value;
    else regs[3] = value;
}
void PPU::OAMDATA(){
    if(is_read){
        if(frame_x <= 64 && frame_x >= 1) retVal = 0xFF;
        else if(frame_x <= 320 && frame_x >= 260) retVal = 0xFF;
        else retVal = OAM[regs[3]];
        setBus(retVal);
    }else{
        writeOAM(value);
    }
}
void PPU::PPUSCROLL(){
    if(is_read) retVal = bus_value;
    else{
        if(wreg == 0){
            treg &= 0x7FE0;
            treg |= value >> 3;
            start_x -= xreg;
            xreg = value & 7;
            start_x += xreg; //fine x update inside line.
        }else{
            treg &= 0xC1F;
            treg |= (value & 7) << 12;
            treg |= (value >> 3) << 5;
        }
        wreg ^= 1;
    }
}
void PPU::PPUADDR(){
    if(is_read) retVal = bus_value;
    else{
        if(wreg == 0){
            int ob = regs[7] & 0x10;
            regs[7] = value; //high byte
            treg &= 0xFF;
            treg |= (value << 8) & 0x3F00;
        } else{
            regs[8] = value; //low byte
            treg &= 0x7F00;
            treg |= value;
            vreg = treg;
            evaluateScroll();
        }
        wreg ^= 1;
    }
}




void PPU::PPUDATA(){
    int increment_vreg = regs[0] & 0x4 ? 32 : 1;
    unsigned short addr = vreg & 0x3FFF;
    if(is_read){
        retVal = buffer;
        if(addr < 0x2000){
            buffer = bus->readCartridge(addr);
        }else if(addr < 0x3F00){
            addr &= 0xFFF;
            addr = getAddress(addr);
            buffer = VRAM[(addr & 0xFFF) >> 10][addr & 0x3FF];
        }else{
            buffer = VRAM[(addr & 0xFFF) >> 10][addr & 0x3FF];
            retVal = (pallete_memory[addr & 0x1F] & 0x3F) | (bus_value & 0xC0);
        }
        setBus(retVal);
    }else{
        if(addr < 0x2000){
            bus->writeCartridge(addr, value);
        }else if(addr < 0x3F00){
            addr &= 0xFFF;
            addr = getAddress(addr);
            if(!write_protected[addr >> 10]) VRAM[addr >> 10][addr & 0x3FF] = value;
        }else{
            if(!(addr & 3)) pallete_memory[addr & 0xF] = pallete_memory[0x10 | (addr & 0xF)] = value & 0x3F;
            else pallete_memory[addr & 0x1F] = value & 0x3F;
        }
    }
    vreg += increment_vreg;
    vreg %= 0x8000;
}


void PPU::setVblank(){
    if(regs[0] & 0x80){
        bus->cpu->nmi_pin = true;
    }
    regs[2] |= 0x80;
}

void PPU::clearVblank(){
    regs[2] &= ~0x20;
    regs[2] &= ~0x40;
    regs[2] &= ~0x80;
}


void PPU::move(){
    ++frame_x;
    if(frame_x == 341){
        frame_x = 0;
        frame_y++;
    }
    if(frame_y == scanlines + 1){
        frame_y = 0;
    }
    if(frame_y < 240 && frame_x == 256){
        evaluateSprites(frame_y+1);
    }
    if(frame_x < 256 && frame_y < 240){
        int current_x = start_x;
        int current_y = start_y;
        if(current_x >= 512) current_x -= 512;
        if(current_y >= 480) current_y -= 480;
        //Background
        unsigned short address = 0;
        if(current_x >= 256) address += 0x400;
        if(current_y >= 240) address += 0x800;
        address = getAddress(address);
        current_x %= 256, current_y %= 240;
        int memplc = address + 0x3C0 + (current_x/32) + 8*(current_y/32);
        int pallete_selector;
        if((current_y % 32) >= 16){
            if((current_x % 32) >= 16) pallete_selector = 6;
            else  pallete_selector = 4;
        }else{
            if((current_x % 32) >= 16) pallete_selector = 2;
            else pallete_selector = 0;
        }
        address += (current_x & 0xFF) >> 3;
        address += (current_y >> 3) << 5;
        unsigned short offset = 16 * VRAM[(address & 0xFFF) >> 10][address & 0x3FF];
        if((regs[0] & 0x10)) offset += 0x1000;
        int tile_y = current_y & 7;
        int tile_x = current_x & 7;
        unsigned char color_bit_zero = bus->readCartridge(offset+tile_y); 
        unsigned char color_bit_one = bus->readCartridge(offset+tile_y+8);
        int _color = ((color_bit_zero & (1 << (7-tile_x)))? 1 : 0) + ((color_bit_one & (1 << (7-tile_x)))? 2 : 0);
        int pal = (VRAM[(memplc & 0xFFF) >> 10][memplc & 0x3FF] >> pallete_selector) & 3;
        unsigned short bg = _color ?  pal * 4 + _color : 0;
        if(frame_x < 8 && (!(regs[1] & 0x2))) bg = 0;
        if(!(regs[1] & 8)) bg = 0;

 
        //Sprites
        if(bg != 0 && sprzr[frame_x] && frame_y <= 239){
            regs[2] |= 0x40; 
        }
        unsigned short res = bg;
        for(int i=0;i<spr[frame_x].size();i++){
            unsigned short &color = spr[frame_x][i].first;
            bool &hid = spr[frame_x][i].second;
            if(color != 0){
                if(hid && bg != 0) res = bg;
                else res = color;
            }
        }
        unsigned char color = pallete_memory[res];
        if(regs[1] & 1) color &= 0x30;
        Color &pixel = color_pallete[regs[1] >> 5][color];
        framebuffer[frame_y * 256 + frame_x] = 0xFF + (pixel.R << 8) | (pixel.G << 16) | (pixel.B << 24);
        start_x++;
    }
    
    if(frame_x == 256 && (frame_y < 240 || frame_y == scanlines) && (regs[1] & 0x18)){
        int val = (0x7000 & vreg) >> 12;
        if(val == 7){
            vreg &= 0x0FFF;
            val = (vreg & 0x3E0) >> 5;
            if(val == 29){
                val = 0;
                vreg ^= 0x800;
                if(vreg & 0x800) start_y = 240;
                else start_y = 0;
            }else if(val == 31){
                if(vreg & 0x800) start_y = 240;
                else start_y = 0;
                val = 0;
            }else{
                start_y++;
                val += 1;
            }
            vreg &= ~ 0x3E0;
            vreg |= val << 5;
        }else{
            vreg += 0x1000;
            start_y++;
        }
        
    }
    if(frame_y == 241 && frame_x == 1){
        setVblank();
    }
    if(frame_y == scanlines && frame_x == 1){
        clearVblank();
        if(bus_set + 50000 < bus->cpu->total_cycles) bus_value = 0;
        okVblank = true;
        //if(regs[1] & 0x18) vreg = treg;
    }
    if(frame_x == 260 && (frame_y < 240 || frame_y == scanlines)){ //not correct but working.
        if((regs[1] & 0x18)) bus->cartridge->Clockmm3();
    }
    if(frame_y == 261 && scanlines == 261 && frame_x == 339){
        if(even && (regs[1] & 0x18)){
            frame_y = 0;
            frame_x = -1;
        }
        even ^= 1;
    }
    if(frame_y == scanlines && frame_x >= 280 && frame_x <= 304){
        if(regs[1] & 0x18) evaluateScrollY();
        else start_y = 0;
    }
    if(frame_x == 257 && (frame_y < 240 || frame_y == scanlines)){
        if((regs[1] & 0x18)) evaluateScrollX();
        else start_x = 0;
    }
    if(frame_y == scanlines && frame_x >= 257 && frame_x <= 320) regs[3] = 0;
}

//no copy treg to vreg here

void PPU::evaluateScroll(){
    start_y = (((vreg & 0x3E0) >> 5) << 3) + ((vreg >> 12) & 7);
    if(vreg & 0x800) start_y += 240;
    start_y %= 480;
    start_x = ((vreg & 0x1F) << 3) + (xreg & 7);
    if(vreg & 0x400) start_x += 256;
}

void PPU::evaluateScrollY(){
    vreg &= ~0x7BE0;
    vreg |= 0x7BE0 & treg;
    start_y = (((vreg & 0x3E0) >> 5) << 3) + ((vreg >> 12) & 7);
    if(vreg & 0x800) start_y += 240;
    start_y %= 480;
}
//sometimes it changes mid screen
void PPU::evaluateScrollX(){
    vreg &= ~0x41F;
    vreg |= 0x41F & treg;
    start_x = ((vreg & 0x1F) << 3) + (xreg & 7);
    if(vreg & 0x400) start_x += 256;
}

void PPU::evaluateSprites(int frame_y){
    //Once per line...
    for(int x=0;x<256;x++){
        sprzr[x] = false;
        spr[x].clear();
    }
    if(!(regs[1] & 0x18)) return;
    bool mode = regs[0] & 0x20 ? true : false;//true means 8x16, false means 8x8
    unsigned long long sprites = 0; //sprites on this line
    for(int i=0;i<=63;i++){
        unsigned char addr = regs[3] + 4*i;
        int ysz = mode ? 16 : 8;
        unsigned char y = OAM[addr] + 1;
        if(!y) continue;
        if(frame_y >= y && y + ysz - 1 >= frame_y){
            if(__builtin_popcountll(sprites) == 8){
                regs[2] |= 0x20;
                break;
            }else sprites |= (1LL << i);
        }
    }
    if(!(regs[1] & 0x10)) return;
    
    unsigned short table = (regs[0] & 8)  && (!mode) ? 0x1000 : 0; 
    for(int i=63;i>=0;i--){
        if(!(sprites & (1LL << i))) continue;
        unsigned char addr = regs[3] + 4*i;
        unsigned short offset = table; 
        int ysz;
        if(mode){
            ysz = 16;
            if(OAM[addr + 1] & 1) offset += 0x1000;
            offset += 16 * (OAM[addr + 1] & 0xFE);
        }else{
            ysz = 8;
            offset += 16 * OAM[addr + 1]; 
        }
        unsigned char y = OAM[addr] + 1;
        if(!y) continue;
        unsigned char x = OAM[addr + 3];
        if(y > frame_y || y + ysz - 1 < frame_y) continue;
        bool hidden = OAM[addr + 2] & 0x20 ? true : false;
        bool flipx = OAM[addr + 2] & 0x40 ? true : false;
        bool flipy = OAM[addr + 2] & 0x80 ? true : false;
        int color_pat = OAM[addr + 2] & 3;
        
        int j = frame_y - y;
        int ry = ysz == 8 ? (flipy ? y + 7 - j: y + j) : (flipy ? y + 15 - j : y + j);
        j = ry - y;
        unsigned char color_bit_zero, color_bit_one;
        if(j < 8){
            color_bit_zero = bus->cartridge->readMemory(offset+j);
            color_bit_one = bus->cartridge->readMemory(offset+j+8);
        }else{
            color_bit_zero = bus->cartridge->readMemory(offset+8+j); 
            color_bit_one = bus->cartridge->readMemory(offset+16+j);
        }
        for(int k=0;k<8;k++){
            unsigned curColor = (color_bit_zero & (1 << (7-k)))? 1 : 0;
            curColor += (color_bit_one & (1 << (7-k)))? 2 : 0;
            int rx = flipx ? x + 7 - k : x + k;
            if(rx >= 256 || ry >= 240 || curColor == 0) continue;
            if(rx < 8 && (!(regs[1] & 4))){
                continue;
            }
            if(curColor != 0){
                spr[rx].push_back({0x10+color_pat*4 + curColor, hidden});
            }
            
            if(i == 0 && curColor != 0&& rx != 255 && y != 240){
                sprzr[rx] = true;
            }
        }
    }
}


void PPU::powerON(){
    okVblank = false;
    frame_x = frame_y = start_x = start_y = 0;
    memset(vram, 0, sizeof(vram));
    for(int i=0;i<4;i++) VRAM[i] = vram + 0x400 * i, write_protected[i] = false;
    memset(pallete_memory, 0, sizeof(pallete_memory));
    memset(regs, 0, sizeof(regs));
    memset(OAM, 0, sizeof(OAM));
}

//address from 0 to 0xFFF based on mirroring
unsigned short PPU::getAddress(unsigned short addr){
    switch(mirror){
        case 0:
            addr &= ~0x400;
            if(addr >= 0x800) addr -= 0x400;
            break;
        case 1: 
            addr &= ~0x800;
            break;
        case 2:
            //do nothing
            break;
        case 3:
            addr &= 0x3FF;
            break;
        case 4:
            addr &= 0x3FF;
            addr += 0x400;
            break;
    }
    return addr;
}