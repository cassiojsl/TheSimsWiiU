import sys, struct
# Disassembles a stretch of a HIT file, operand sizes as FreeSO's interpreter reads them.
path, start, count = sys.argv[1], int(sys.argv[2], 0), int(sys.argv[3])
d = open(path, 'rb').read()
names = ['nop','note','note_on','note_off','loadb','loadl','set','call','return','wait','callentrypoint','wait_samp','end','jump','test','nop',
 'add','sub','div','mul','cmp','less','greater','not','rand','abs','limit','error','assert','addtogroup','removefromgroup','getvar',
 'loop','setloop','callback','smartadd','smartremove','smartremoveall','smartsetcrit','smartchoose','and','nand','or','nor','xor','max','min','inc',
 'dec','printreg','playtrack','killtrack','push','pushmask','pushvars','callmask','callpush','pop','test1','test2','test3','test4','ifequal','ifnotequal',
 'ifgreater','ifless','ifgreatoreq','iflessoreq','smartsetlist','seqgroupkill','seqgroupwait','seqgroupreturn','getsrcdatafield','seqgrouptrackid','setll','setlt','settl','waitequal','waitnotequal','waitgreater',
 'waitless','waitgreatoreq','waitlessoreq','duck','unduck','testx','setlg','setgl','throw','setsrcdatafield','stoptrack','setchanreg','playnote','stopnote','killnote','smartindex','noteonloop']
ops = {  # operand layout: b = byte, l = int32
 'note_on':'b','loadb':'bb','loadl':'bl','set':'bb','call':'l','wait':'b','end':'','jump':'J','test':'b','add':'bb','sub':'bb','div':'bb','mul':'bb','cmp':'bb',
 'rand':'bbb','smartchoose':'b','max':'bl','min':'bl','playtrack':'b','killtrack':'b','ifequal':'l','ifnotequal':'l','ifgreater':'l','ifless':'l','ifgreatoreq':'l','iflessoreq':'l',
 'smartsetlist':'b','seqgroupkill':'b','seqgroupreturn':'b','getsrcdatafield':'bbb','seqgrouptrackid':'bb','setll':'bb','setlt':'bb','settl':'bb','waitequal':'bb',
 'setlg':'bl','setgl':'bl','setsrcdatafield':'bbb','stoptrack':'b','smartindex':'bb','noteonloop':'b'}
pc = start
for _ in range(count):
    op = d[pc]; pc += 1
    n = names[op] if op < len(names) else '?%d' % op
    args = []
    for t in ops.get(n, ''):
        if t == 'b':
            args.append(d[pc]); pc += 1
        elif t == 'l':
            args.append(struct.unpack('<i', d[pc:pc+4])[0]); pc += 4
        elif t == 'J':
            b = d[pc]
            if b > 15:
                args.append('lit %d' % struct.unpack('<i', d[pc:pc+4])[0]); pc += 4
            else:
                args.append('var %d' % b); pc += 1
                if d[pc] == 0: pc += 3
    print('%6d %-16s %s' % (pc, n, args))
    if n in ('end', 'return'):
        break
