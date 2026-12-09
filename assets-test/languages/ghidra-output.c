typedef unsigned char   undefined;

typedef unsigned char    byte;
typedef unsigned int    uint;
typedef unsigned char    undefined1;
typedef unsigned short    undefined2;
typedef unsigned int    undefined4;
typedef unsigned long long    undefined8;

typedef struct _config _config, *P_config;

struct _config {
    uint flags;
    char *name;
    undefined4 timeout;
};



/* WARNING: Removing unreachable block (ram,0x00401052) */

undefined4 __cdecl FUN_00401000(int param_1,char *param_2)

{
  uint uVar1;
  int iVar2;
  char *pcVar3;
  undefined local_28 [16];

  if (param_1 < 1) {
    return 0xffffffff;
  }
  uVar1 = 0;
  pcVar3 = param_2;
  do {
    if (*pcVar3 == '\0') break;
    uVar1 = uVar1 * 0x1f + (int)*pcVar3;
    pcVar3 = pcVar3 + 1;
  } while (pcVar3 != param_2 + param_1);
  iVar2 = FUN_00401100(local_28,s_config_ini_00403000,uVar1 & 0xff);
  if (iVar2 == 0) goto LAB_00401090;
  *(undefined4 *)(DAT_00403020 + 4) = CONCAT22((short)(uVar1 >> 0x10),(short)iVar2);
LAB_00401090:
  return uVar1;
}



void FUN_00401100(undefined *param_1,char *param_2,byte param_3)

{
  int in_EAX;
  undefined4 unaff_ESI;

  if ((param_3 & 1) != 0) {
    *param_1 = (char)in_EAX;
    halt_baddata();
  }
  _strcpy((char *)param_1,param_2);
  PTR_DAT_00403040 = (undefined *)ZEXT48(unaff_ESI);
  return;
}
