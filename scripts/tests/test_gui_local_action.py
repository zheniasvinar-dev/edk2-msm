"""Run the actual branch that keeps board USB actions inside the active GUI."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from firmware_harness import ROOT


class GuiLocalAction(unittest.TestCase):
    def test_only_flagged_local_action_consumes_selection_even_on_error(self):
        source=(ROOT/'GPLDrivers/Library/SimpleInit/src/gui/interface/core/bootmenu.c').read_text()
        body=source[source.index('static bool bootmenu_gui_action'):source.index('\n#endif',source.index('static bool bootmenu_gui_action'))]
        harness=r'''
#include <stdbool.h>
#include <assert.h>
#include <string.h>
enum{BOOT_EFI=1,BOOT_UEFI_OPTION=2};
typedef struct{int mode;char key[80],ident[80];}boot_config;
static bool Flag;static unsigned Runs,Redraws;static int Result;
static bool confd_get_boolean_base(const char*Base,const char*Key,bool Default){
 assert(!strcmp(Base,"boot.configs.usb-menu.extra")&&!strcmp(Key,"laurel_menu_action")&&!Default);return Flag;
}
static int boot_name(const char*Name){assert(!strcmp(Name,"usb-menu"));Runs++;return Result;}
static void*lv_scr_act(void){return(void*)0x1234;}
static void lv_obj_invalidate(void*Screen){assert(Screen==(void*)0x1234);Redraws++;}
'''+body+r'''
int main(void){
 boot_config C={.mode=BOOT_UEFI_OPTION,.key="boot.configs.usb-menu.extra",.ident="usb-menu"};
 assert(!bootmenu_gui_action(&C)&&!Runs&&!Redraws);
 Flag=true;assert(bootmenu_gui_action(&C)&&Runs==1&&Redraws==1);
 Result=-1;assert(bootmenu_gui_action(&C)&&Runs==2&&Redraws==2);
 C.mode=BOOT_EFI;assert(!bootmenu_gui_action(&C)&&Runs==2&&Redraws==2);return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory);(p/'test.c').write_text(harness)
            subprocess.run(['gcc-15','-std=gnu11','-O2','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined',str(p/'test.c'),'-o',str(p/'test')],
                check=True,capture_output=True,text=True)
            subprocess.run([str(p/'test')],check=True,capture_output=True,text=True)
