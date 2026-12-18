static unsigned test_task=0x2e3028,test_sp=0x397968;
static unsigned sdword(unsigned a){
    switch(a){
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
