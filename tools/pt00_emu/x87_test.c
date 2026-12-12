/* Run from an x86 MSVC developer prompt: cl /O2 /utf-8 x87_test.c && x87_test
 * No DLL required. Execute the same two bytes on the CPU and via x87().
 * Compare every live slot, not just ST(0). Memory operands use [eax]. */
#define PT00_EMU_LIBRARY
#include "emu.c"

static int cases, failures, rotation;
#define OP(a,b) case ((a)<<8 | (b)): __asm { lea eax, mem } __asm { _emit a } __asm { _emit b } break;
#define ALL(a,b) OP(a,b##0) OP(a,b##1) OP(a,b##2) OP(a,b##3) \
                 OP(a,b##4) OP(a,b##5) OP(a,b##6) OP(a,b##7)
#define HIGH(a,b) OP(a,b##8) OP(a,b##9) OP(a,b##A) OP(a,b##B) \
                  OP(a,b##C) OP(a,b##D) OP(a,b##E) OP(a,b##F)
#define ARITH(a) ALL(a,0xC) HIGH(a,0xC) ALL(a,0xE) HIGH(a,0xE) ALL(a,0xF) HIGH(a,0xF)

static void check(int code, int depth, int after, double x, double y,
                  unsigned short cw, int64_t data, int mask) {
  double inputs[8] = {x,y,3,5,7,11,13,17}, outputs[8] = {0};
  unsigned short sw, oldcw, resultcw;
  int64_t mem = data;
  int i, bad;
  ++cases;
  g_fptop = rotation;
  g_fpu_sw = 0;
  g_fpu_cw = cw;
  for (i=depth-1; i>=0; --i) fp_push(inputs[i]);
  cpu.eip = IMAGE_BASE;
  cpu.eax = IMAGE_BASE+256;
  memcpy(gp(cpu.eax), &data, 8);
  wr8(cpu.eip, code>>8);
  wr8(cpu.eip+1, code&255);
  /* Feed the opcode directly so unsupported forms report a single failure. */
  if (code==0xdbe2) {
    fp_cmp(2,3);
    g_fpu_sw |= 0x21;
  }
  bad = x87(imm8()) != 0 || cpu.eip != IMAGE_BASE+2;
  __asm {
    fnstcw oldcw
    fninit
    fldcw cw
    mov ecx,rotation
    jecxz rotated
  rotate_top:
    fincstp
    loop rotate_top
  rotated:
    mov ecx, depth
    jecxz loaded
  pushing:
    dec ecx
    fld qword ptr inputs[ecx*8]
    test ecx,ecx
    jnz pushing
  loaded:
  }
  /* MSVC can use eax to dispatch switch. Reload the address in each case. */
  if (code==0xdbe2) { __asm { fcom st(1) } }
  switch(code) {
    ARITH(0xD8) ARITH(0xDC) ARITH(0xDE)
    ALL(0xDD,0xD) HIGH(0xDD,0xD) HIGH(0xD9,0xC) ALL(0xD9,0xC)
    OP(0xD9,0xF3) OP(0xD9,0xFB) OP(0xD9,0xFC) OP(0xD9,0xF5) OP(0xD9,0xF8)
    OP(0xD9,0xF7) OP(0xD9,0xE1) OP(0xDE,0xD9) OP(0xDA,0xE9)
    OP(0xDB,0xE3) OP(0xDB,0xE2) OP(0xDF,0x10) OP(0xDB,0x10)
    OP(0xD9,0xF1) OP(0xD9,0xF2) OP(0xD9,0xF9) OP(0xD9,0xF6)
    OP(0xDF,0x00) OP(0xDF,0x28) OP(0xDF,0x18) OP(0xDF,0x38) OP(0xDB,0x18)
    default: abort();
  }
  __asm {
    fnstcw resultcw
    fnstsw sw
    xor ecx,ecx
  popping:
    cmp ecx,after
    jge done
    fstp qword ptr outputs[ecx*8]
    inc ecx
    jmp popping
  done:
    fninit
    fldcw oldcw
  }
  bad |= resultcw != g_fpu_cw;
  bad |= memcmp(&mem,gp(IMAGE_BASE+256),8)!=0;
  bad |= g_fptop != ((sw>>11)&7);
  wr8(cpu.eip,0xE0);
  bad |= x87(0xDF)!=0;
  bad |= ((cpu.eax ^ sw) & (mask|0x3800))!=0;
  for(i=0;i<after;i++) {
    double v=*XP(i);
    if (v==outputs[i] && signbit(v)==signbit(outputs[i])) continue;
    /* Only host libm transcendental results get a tolerance. */
    if ((code & 0xfff0)==0xd9f0 && fabs(v-outputs[i])<=1e-14 && outputs[i]!=0) continue;
    bad=1; break;
  }
  if(bad) {
    ++failures;
    if(failures<=30) printf("FAIL %04x x=%g cw=%04x slot=%d TOP=%d/%d sw=%04x/%04x\n",
        code,x,cw,i,g_fptop,(sw>>11)&7,cpu.eax&65535,sw);
  }
}
static void suite(void) {
  int a,b,i;
  for(a=0xd8;a<=0xde;a+=2) {
    if(a==0xda) continue;
    for(b=0xc0;b<=0xff;b++) if(b<0xd0 || b>=0xe0)
      check(a*256+b,8,a==0xde?7:8,2,19,0x27f,0,0);
  }
  for(i=0;i<8;i++) {
    check(0xddd0+i,8,8,2,19,0x27f,0,0);
    check(0xddd8+i,8,7,2,19,0x27f,0,0);
    check(0xd9c8+i,8,8,2,19,0x27f,0,0);
    if(i<7) check(0xd9c0+i,7,8,2,19,0x27f,0,0);
  }
  for(i=0;i<4;i++) {
    unsigned short cw=0x27f+(i<<10);
    check(0xd9fc,3,3,-2.25,7,cw,0,0);
    check(0xdb18,3,2,2.5,7,cw,-1,0);
    check(0xdf18,3,2,-2.5,7,cw,0,0);
    check(0xdf38,3,2,-2.5,7,cw,0,0);
  }
  check(0xdb10,4,4,1.5,3,0x27f,-1,0);
  check(0xdf10,4,4,2.5,3,0x27f,-1,0);
  check(0xdb18,3,2,NAN,3,0x27f,0,1);
  check(0xdf18,3,2,32767.5,3,0x27f,0,1);
  check(0xdf38,3,2,9223372036854775808.,3,0x27f,0,1);
  check(0xd9f1,4,3,8,3,0x27f,0,0);
  check(0xd9f2,4,5,0.25,3,0x27f,0,0);
  check(0xd9f9,4,3,0.25,3,0x27f,0,0);
  check(0xdbe3,3,0,2,3,0xe7f,0,0x7fff);
  check(0xdbe2,3,3,2,3,0xe7f,0,0x7fff);
  check(0xdf00,2,3,1,2,0x27f,-123,0);
  check(0xdf28,2,3,1,2,0x27f,-4294967311LL,0);
  check(0xdb18,2,1,4294967297.,2,0x27f,0,1);
  check(0xd9f3,4,3,-2,7,0x27f,0,0);
  check(0xd9fb,4,5,0.25,7,0x27f,0,0);
  check(0xd9f5,3,3,7,4,0x27f,0,0x4700);
  check(0xd9f8,3,3,7,4,0x27f,0,0x4700);
  check(0xd9f5,3,3,-7,4,0x27f,0,0x4700);
  check(0xd9f8,3,3,7,-4,0x27f,0,0x4700);
  /* Full stack: DEC rotates ST(7) into ST(0) without overwriting it. */
  check(0xd9f6,8,8,2,3,0x27f,0,0);
  check(0xd9f7,4,3,2,3,0x27f,0,0x3800);
  check(0xd9e1,2,2,-0.,3,0x27f,0,0);
  check(0xded9,4,2,2,3,0x27f,0,0x7d00);
  check(0xdae9,4,2,NAN,3,0x27f,0,0x7d00);
}

int main(void) {
  g_mem=calloc(1,GUEST_SIZE);
  if(!g_mem) return 2;
  for(rotation=0;rotation<8;rotation++) suite();
  printf("%d hardware cases, %d failures\n",cases,failures);
  return failures!=0;
}
