#pragma once

// GCC lets a function keep values in registers over a call when it knows what it calls leaves them alone, whatever the
// calling convention says. A hook that uses more registers than what it's in place of breaks those.
// KeepRegisters<&Hook> goes in place of Hook and gives everything back but the result. Only for hooks whose arguments
// are all in registers

namespace gmx
{
	template <auto Hook>
	__attribute__((naked)) void KeepRegisters()
	{
		asm("push %%rcx\n push %%rdx\n push %%rsi\n push %%rdi\n push %%r8\n push %%r9\n push %%r10\n push %%r11\n"
			"sub $248, %%rsp\n"
			"movaps %%xmm1, 0(%%rsp)\n movaps %%xmm2, 16(%%rsp)\n movaps %%xmm3, 32(%%rsp)\n movaps %%xmm4, 48(%%rsp)\n"
			"movaps %%xmm5, 64(%%rsp)\n movaps %%xmm6, 80(%%rsp)\n movaps %%xmm7, 96(%%rsp)\n movaps %%xmm8, 112(%%rsp)\n"
			"movaps %%xmm9, 128(%%rsp)\n movaps %%xmm10, 144(%%rsp)\n movaps %%xmm11, 160(%%rsp)\n movaps %%xmm12, 176(%%rsp)\n"
			"movaps %%xmm13, 192(%%rsp)\n movaps %%xmm14, 208(%%rsp)\n movaps %%xmm15, 224(%%rsp)\n"
			"call %P0\n"
			"movaps 0(%%rsp), %%xmm1\n movaps 16(%%rsp), %%xmm2\n movaps 32(%%rsp), %%xmm3\n movaps 48(%%rsp), %%xmm4\n"
			"movaps 64(%%rsp), %%xmm5\n movaps 80(%%rsp), %%xmm6\n movaps 96(%%rsp), %%xmm7\n movaps 112(%%rsp), %%xmm8\n"
			"movaps 128(%%rsp), %%xmm9\n movaps 144(%%rsp), %%xmm10\n movaps 160(%%rsp), %%xmm11\n movaps 176(%%rsp), %%xmm12\n"
			"movaps 192(%%rsp), %%xmm13\n movaps 208(%%rsp), %%xmm14\n movaps 224(%%rsp), %%xmm15\n"
			"add $248, %%rsp\n"
			"pop %%r11\n pop %%r10\n pop %%r9\n pop %%r8\n pop %%rdi\n pop %%rsi\n pop %%rdx\n pop %%rcx\n"
			"ret\n"
			:
			: "i"(Hook));
	}
}
