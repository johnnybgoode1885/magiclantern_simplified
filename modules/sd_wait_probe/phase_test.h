static unsigned test_task=0x2e3028,test_sp=0x397968;
static unsigned reads,other;
static unsigned sdword(unsigned a){
    switch(a){
    case 0xc8060080:reads++;return 512;
    case 0xc80600d4:reads++;return 0x8000000e;
    case 0xc8060010:reads++;return 0;
    case 0x397968+172:return 25;
    case 0x397968+176:return 199;
    case 0x397968+228:return 0xfe3ae597;
    case 0x397968+152:return other;
    case 0x397968+160: case 0x397968+128:return 8192;
    case 0x397968+136:return 0x60080;
    case 0x397968+156:return 1000;
    case 0x397968+196:return 0xfe3aad0b;
    case 0x4a54:return 0x2e53c8;
    case 0x2e54c4:return 0xfef2594d;
    case 0x2e54cc:return 2;
    case 0x2e54b8:return test_task;
    case 0x2e3058:return 0x2e3028;
    case 0x2e303c:return 0x2e54b8;
    case 0x2e3074:return 0x200;
    case 0x2e3044:return 0x38fd30;
    case 0x2e3048:return 0x8000;
    case 0x2e3040:return test_sp;
    case 0x39796c:return 3;
    case 0x39798c:return 0x80002223;
    case 0x3979d4:return 0xfe3b0b95;
    case 0x3979f4:return 0xfe3b15f1;
    }
    return 0;
}
