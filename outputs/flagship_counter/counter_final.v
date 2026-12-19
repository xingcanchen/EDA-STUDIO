// Exported by EDA STUDIO
module counter (
  clk,
  \count[0] ,
  \count[1] ,
  \count[2] ,
  \count[3] ,
  \count[4] ,
  \count[5] ,
  \count[6] ,
  \count[7] ,
  \count[8] ,
  \count[9] ,
  \count[10] ,
  \count[11] ,
  \count[12] ,
  \count[13] ,
  \count[14] ,
  \count[15] ,
  \data_in[0] ,
  \data_in[1] ,
  \data_in[2] ,
  \data_in[3] ,
  \data_in[4] ,
  \data_in[5] ,
  \data_in[6] ,
  \data_in[7] ,
  \data_in[8] ,
  \data_in[9] ,
  \data_in[10] ,
  \data_in[11] ,
  \data_in[12] ,
  \data_in[13] ,
  \data_in[14] ,
  \data_in[15] ,
  en,
  load,
  rst_n,
  tc,
  up_down
);

  input clk;
  output \count[0] ;
  output \count[1] ;
  output \count[2] ;
  output \count[3] ;
  output \count[4] ;
  output \count[5] ;
  output \count[6] ;
  output \count[7] ;
  output \count[8] ;
  output \count[9] ;
  output \count[10] ;
  output \count[11] ;
  output \count[12] ;
  output \count[13] ;
  output \count[14] ;
  output \count[15] ;
  input \data_in[0] ;
  input \data_in[1] ;
  input \data_in[2] ;
  input \data_in[3] ;
  input \data_in[4] ;
  input \data_in[5] ;
  input \data_in[6] ;
  input \data_in[7] ;
  input \data_in[8] ;
  input \data_in[9] ;
  input \data_in[10] ;
  input \data_in[11] ;
  input \data_in[12] ;
  input \data_in[13] ;
  input \data_in[14] ;
  input \data_in[15] ;
  input en;
  input load;
  input rst_n;
  output tc;
  input up_down;

  wire $abc$813$new_n69;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[10] ;
  wire $abc$813$new_n70;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[14] ;
  wire $abc$813$new_n79;
  wire $abc$813$new_n130;
  wire $abc$813$new_n169;
  wire $abc$813$new_n168;
  wire $abc$813$new_n165;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$766 ;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[7] ;
  wire $abc$813$new_n117;
  wire $abc$813$new_n171;
  wire $abc$813$new_n103;
  wire $abc$813$new_n172;
  wire $abc$813$new_n104;
  wire $abc$813$new_n173;
  wire $abc$813$new_n128;
  wire $abc$813$new_n174;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$764 ;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[8] ;
  wire $abc$813$new_n118;
  wire $abc$813$new_n176;
  wire $abc$813$new_n177;
  wire $abc$813$new_n178;
  wire $abc$813$new_n80;
  wire $abc$813$new_n72;
  wire $abc$813$new_n179;
  wire $abc$813$new_n180;
  wire $abc$813$new_n129;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$762 ;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[9] ;
  wire $abc$813$new_n119;
  wire $abc$813$new_n182;
  wire $abc$813$new_n183;
  wire $abc$813$new_n105;
  wire $abc$813$new_n184;
  wire $abc$813$new_n185;
  wire $abc$813$new_n186;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$760 ;
  wire $abc$813$new_n188;
  wire $abc$813$new_n81;
  wire $abc$813$new_n120;
  wire $abc$813$new_n189;
  wire $abc$813$new_n106;
  wire $abc$813$new_n190;
  wire $abc$813$new_n191;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$758 ;
  wire $abc$813$new_n193;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[11] ;
  wire $abc$813$new_n121;
  wire $abc$813$new_n194;
  wire $abc$813$new_n107;
  wire $abc$813$new_n195;
  wire $abc$813$new_n196;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$756 ;
  wire $abc$813$new_n198;
  wire $abc$813$new_n82;
  wire $abc$813$new_n108;
  wire $abc$813$new_n199;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[12] ;
  wire $abc$813$new_n122;
  wire $abc$813$new_n200;
  wire $abc$813$new_n201;
  wire $abc$813$new_n202;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$754 ;
  wire $abc$813$new_n204;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[13] ;
  wire $abc$813$new_n123;
  wire $abc$813$new_n205;
  wire $abc$813$new_n109;
  wire $abc$813$new_n206;
  wire $abc$813$new_n207;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$752 ;
  wire $abc$813$new_n83;
  wire $abc$813$new_n209;
  wire $abc$813$new_n110;
  wire $abc$813$new_n210;
  wire $abc$813$new_n124;
  wire $abc$813$new_n211;
  wire $abc$813$new_n212;
  wire $abc$813$new_n213;
  wire $abc$813$new_n214;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$750 ;
  wire $abc$813$new_n84;
  wire $abc$813$new_n85;
  wire $abc$813$new_n86;
  wire $abc$813$new_n87;
  wire $abc$813$new_n88;
  wire $abc$813$new_n71;
  wire $abc$813$new_n89;
  wire $abc$813$new_n90;
  wire $abc$813$new_n91;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[5] ;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[4] ;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[1] ;
  wire $abc$813$new_n92;
  wire $abc$813$new_n93;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[15] ;
  wire $abc$813$new_n94;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:19$add$3.$auto$alumacc.cc:578:replace_alu$72.P[0] ;
  wire $abc$813$new_n95;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[2] ;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[3] ;
  wire \$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[6] ;
  wire $abc$813$new_n96;
  wire $abc$813$new_n97;
  wire $abc$813$new_n99;
  wire $abc$813$new_n100;
  wire $abc$813$new_n101;
  wire $abc$813$new_n102;
  wire $abc$813$new_n73;
  wire $abc$813$new_n111;
  wire $abc$813$new_n112;
  wire $abc$813$new_n75;
  wire $abc$813$new_n113;
  wire $abc$813$new_n114;
  wire $abc$813$new_n115;
  wire $abc$813$new_n116;
  wire $abc$813$new_n74;
  wire $abc$813$new_n76;
  wire $abc$813$new_n77;
  wire $abc$813$new_n78;
  wire $abc$813$new_n125;
  wire $abc$813$new_n126;
  wire $abc$813$new_n127;
  wire $abc$813$new_n131;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$780 ;
  wire $abc$813$new_n133;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$778 ;
  wire $abc$813$new_n135;
  wire $abc$813$new_n136;
  wire $abc$813$new_n137;
  wire $abc$813$new_n138;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$776 ;
  wire $abc$813$new_n140;
  wire $abc$813$new_n141;
  wire $abc$813$new_n142;
  wire $abc$813$new_n143;
  wire $abc$813$new_n144;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$774 ;
  wire $abc$813$new_n146;
  wire $abc$813$new_n147;
  wire $abc$813$new_n148;
  wire $abc$813$new_n149;
  wire $abc$813$new_n150;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$772 ;
  wire $abc$813$new_n152;
  wire $abc$813$new_n153;
  wire $abc$813$new_n154;
  wire $abc$813$new_n155;
  wire $abc$813$new_n156;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$770 ;
  wire $abc$813$new_n158;
  wire $abc$813$new_n159;
  wire $abc$813$new_n160;
  wire $abc$813$new_n161;
  wire $abc$813$new_n162;
  wire \$abc$813$auto$rtlil.cc:3445:MuxGate$768 ;
  wire $abc$813$new_n164;
  wire $abc$813$new_n166;
  wire $abc$813$new_n167;

  INV_X1 $abc$813$blif$813$0 (.A(en), .ZN($abc$813$new_n69));
  INV_X1 $abc$813$blif$813$1 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[10] ), .ZN($abc$813$new_n70));
  INV_X1 $abc$813$blif$813$10 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[14] ), .ZN($abc$813$new_n79));
  AOI22_X1 $abc$813$blif$813$100 (.A1(load), .A2(\data_in[6] ), .B1($abc$813$new_n130), .B2(\count[6] ), .ZN($abc$813$new_n169));
  OAI21_X1 $abc$813$blif$813$101 (.A($abc$813$new_n169), .B1($abc$813$new_n168), .B2($abc$813$new_n165), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$766 ));
  XNOR2_X1 $abc$813$blif$813$102 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[7] ), .B($abc$813$new_n117), .ZN($abc$813$new_n171));
  OAI21_X1 $abc$813$blif$813$103 (.A(up_down), .B1(\count[7] ), .B2($abc$813$new_n103), .ZN($abc$813$new_n172));
  OAI22_X1 $abc$813$blif$813$104 (.A1(up_down), .A2($abc$813$new_n171), .B1($abc$813$new_n172), .B2($abc$813$new_n104), .ZN($abc$813$new_n173));
  AOI222_X1 $abc$813$blif$813$105 (.A1(load), .A2(\data_in[7] ), .B1($abc$813$new_n128), .B2($abc$813$new_n173), .C1($abc$813$new_n130), .C2(\count[7] ), .ZN($abc$813$new_n174));
  INV_X1 $abc$813$blif$813$106 (.A($abc$813$new_n174), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$764 ));
  XNOR2_X1 $abc$813$blif$813$107 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[8] ), .B($abc$813$new_n118), .ZN($abc$813$new_n176));
  OAI21_X1 $abc$813$blif$813$108 (.A(up_down), .B1($abc$813$new_n104), .B2(\count[8] ), .ZN($abc$813$new_n177));
  AOI21_X1 $abc$813$blif$813$109 (.A($abc$813$new_n177), .B1($abc$813$new_n104), .B2(\count[8] ), .ZN($abc$813$new_n178));
  INV_X1 $abc$813$blif$813$11 (.A(\count[2] ), .ZN($abc$813$new_n80));
  AOI21_X1 $abc$813$blif$813$110 (.A($abc$813$new_n178), .B1($abc$813$new_n176), .B2($abc$813$new_n72), .ZN($abc$813$new_n179));
  AOI22_X1 $abc$813$blif$813$111 (.A1(load), .A2(\data_in[8] ), .B1($abc$813$new_n130), .B2(\count[8] ), .ZN($abc$813$new_n180));
  OAI21_X1 $abc$813$blif$813$112 (.A($abc$813$new_n180), .B1($abc$813$new_n179), .B2($abc$813$new_n129), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$762 ));
  XOR2_X1 $abc$813$blif$813$113 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[9] ), .B($abc$813$new_n119), .Z($abc$813$new_n182));
  AOI21_X1 $abc$813$blif$813$114 (.A(\count[9] ), .B1($abc$813$new_n104), .B2(\count[8] ), .ZN($abc$813$new_n183));
  NOR3_X1 $abc$813$blif$813$115 (.A1($abc$813$new_n72), .A2($abc$813$new_n105), .A3($abc$813$new_n183), .ZN($abc$813$new_n184));
  AOI21_X1 $abc$813$blif$813$116 (.A($abc$813$new_n184), .B1($abc$813$new_n182), .B2($abc$813$new_n72), .ZN($abc$813$new_n185));
  AOI22_X1 $abc$813$blif$813$117 (.A1(load), .A2(\data_in[9] ), .B1($abc$813$new_n130), .B2(\count[9] ), .ZN($abc$813$new_n186));
  OAI21_X1 $abc$813$blif$813$118 (.A($abc$813$new_n186), .B1($abc$813$new_n185), .B2($abc$813$new_n129), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$760 ));
  OAI21_X1 $abc$813$blif$813$119 (.A(up_down), .B1(\count[10] ), .B2($abc$813$new_n105), .ZN($abc$813$new_n188));
  INV_X1 $abc$813$blif$813$12 (.A(\count[4] ), .ZN($abc$813$new_n81));
  XNOR2_X1 $abc$813$blif$813$120 (.A($abc$813$new_n70), .B($abc$813$new_n120), .ZN($abc$813$new_n189));
  OAI22_X1 $abc$813$blif$813$121 (.A1($abc$813$new_n106), .A2($abc$813$new_n188), .B1($abc$813$new_n189), .B2(up_down), .ZN($abc$813$new_n190));
  AOI222_X1 $abc$813$blif$813$122 (.A1(load), .A2(\data_in[10] ), .B1($abc$813$new_n128), .B2($abc$813$new_n190), .C1($abc$813$new_n130), .C2(\count[10] ), .ZN($abc$813$new_n191));
  INV_X1 $abc$813$blif$813$123 (.A($abc$813$new_n191), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$758 ));
  OAI21_X1 $abc$813$blif$813$124 (.A(up_down), .B1(\count[11] ), .B2($abc$813$new_n106), .ZN($abc$813$new_n193));
  XNOR2_X1 $abc$813$blif$813$125 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[11] ), .B($abc$813$new_n121), .ZN($abc$813$new_n194));
  OAI22_X1 $abc$813$blif$813$126 (.A1($abc$813$new_n107), .A2($abc$813$new_n193), .B1($abc$813$new_n194), .B2(up_down), .ZN($abc$813$new_n195));
  AOI222_X1 $abc$813$blif$813$127 (.A1(load), .A2(\data_in[11] ), .B1($abc$813$new_n128), .B2($abc$813$new_n195), .C1($abc$813$new_n130), .C2(\count[11] ), .ZN($abc$813$new_n196));
  INV_X1 $abc$813$blif$813$128 (.A($abc$813$new_n196), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$756 ));
  OAI21_X1 $abc$813$blif$813$129 (.A(up_down), .B1(\count[12] ), .B2($abc$813$new_n107), .ZN($abc$813$new_n198));
  INV_X1 $abc$813$blif$813$13 (.A(\count[10] ), .ZN($abc$813$new_n82));
  NOR2_X1 $abc$813$blif$813$130 (.A1($abc$813$new_n108), .A2($abc$813$new_n198), .ZN($abc$813$new_n199));
  XNOR2_X1 $abc$813$blif$813$131 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[12] ), .B($abc$813$new_n122), .ZN($abc$813$new_n200));
  AOI21_X1 $abc$813$blif$813$132 (.A($abc$813$new_n199), .B1($abc$813$new_n200), .B2($abc$813$new_n72), .ZN($abc$813$new_n201));
  AOI22_X1 $abc$813$blif$813$133 (.A1(load), .A2(\data_in[12] ), .B1($abc$813$new_n130), .B2(\count[12] ), .ZN($abc$813$new_n202));
  OAI21_X1 $abc$813$blif$813$134 (.A($abc$813$new_n202), .B1($abc$813$new_n201), .B2($abc$813$new_n129), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$754 ));
  OAI21_X1 $abc$813$blif$813$135 (.A(up_down), .B1(\count[13] ), .B2($abc$813$new_n108), .ZN($abc$813$new_n204));
  XNOR2_X1 $abc$813$blif$813$136 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[13] ), .B($abc$813$new_n123), .ZN($abc$813$new_n205));
  OAI22_X1 $abc$813$blif$813$137 (.A1($abc$813$new_n109), .A2($abc$813$new_n204), .B1($abc$813$new_n205), .B2(up_down), .ZN($abc$813$new_n206));
  AOI222_X1 $abc$813$blif$813$138 (.A1(load), .A2(\data_in[13] ), .B1($abc$813$new_n128), .B2($abc$813$new_n206), .C1($abc$813$new_n130), .C2(\count[13] ), .ZN($abc$813$new_n207));
  INV_X1 $abc$813$blif$813$139 (.A($abc$813$new_n207), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$752 ));
  INV_X1 $abc$813$blif$813$14 (.A(\count[12] ), .ZN($abc$813$new_n83));
  NOR2_X1 $abc$813$blif$813$140 (.A1(\count[14] ), .A2($abc$813$new_n109), .ZN($abc$813$new_n209));
  NAND2_X1 $abc$813$blif$813$141 (.A1(up_down), .A2($abc$813$new_n110), .ZN($abc$813$new_n210));
  XNOR2_X1 $abc$813$blif$813$142 (.A($abc$813$new_n79), .B($abc$813$new_n124), .ZN($abc$813$new_n211));
  OAI22_X1 $abc$813$blif$813$143 (.A1($abc$813$new_n209), .A2($abc$813$new_n210), .B1($abc$813$new_n211), .B2(up_down), .ZN($abc$813$new_n212));
  NAND2_X1 $abc$813$blif$813$144 (.A1($abc$813$new_n128), .A2($abc$813$new_n212), .ZN($abc$813$new_n213));
  AOI22_X1 $abc$813$blif$813$145 (.A1(load), .A2(\data_in[14] ), .B1($abc$813$new_n130), .B2(\count[14] ), .ZN($abc$813$new_n214));
  NAND2_X1 $abc$813$blif$813$146 (.A1($abc$813$new_n213), .A2($abc$813$new_n214), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$750 ));
  INV_X1 $abc$813$blif$813$15 (.A(\count[14] ), .ZN($abc$813$new_n84));
  NOR2_X1 $abc$813$blif$813$16 (.A1(\count[0] ), .A2(\count[1] ), .ZN($abc$813$new_n85));
  NOR4_X1 $abc$813$blif$813$17 (.A1(\count[8] ), .A2(up_down), .A3(\count[15] ), .A4(\count[7] ), .ZN($abc$813$new_n86));
  NAND2_X1 $abc$813$blif$813$18 (.A1($abc$813$new_n85), .A2($abc$813$new_n86), .ZN($abc$813$new_n87));
  NOR3_X1 $abc$813$blif$813$19 (.A1(\count[12] ), .A2(\count[13] ), .A3(\count[14] ), .ZN($abc$813$new_n88));
  INV_X1 $abc$813$blif$813$2 (.A(\count[8] ), .ZN($abc$813$new_n71));
  NOR4_X1 $abc$813$blif$813$20 (.A1(\count[5] ), .A2(\count[9] ), .A3(\count[10] ), .A4(\count[11] ), .ZN($abc$813$new_n89));
  NOR4_X1 $abc$813$blif$813$21 (.A1(\count[6] ), .A2(\count[2] ), .A3(\count[3] ), .A4(\count[4] ), .ZN($abc$813$new_n90));
  NAND3_X1 $abc$813$blif$813$22 (.A1($abc$813$new_n88), .A2($abc$813$new_n89), .A3($abc$813$new_n90), .ZN($abc$813$new_n91));
  NOR4_X1 $abc$813$blif$813$23 (.A1(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[9] ), .A2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[5] ), .A3(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[4] ), .A4(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[1] ), .ZN($abc$813$new_n92));
  NAND3_X1 $abc$813$blif$813$24 (.A1($abc$813$new_n70), .A2(up_down), .A3($abc$813$new_n92), .ZN($abc$813$new_n93));
  NOR3_X1 $abc$813$blif$813$25 (.A1(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[13] ), .A2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[14] ), .A3(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[15] ), .ZN($abc$813$new_n94));
  NOR4_X1 $abc$813$blif$813$26 (.A1(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[8] ), .A2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:19$add$3.$auto$alumacc.cc:578:replace_alu$72.P[0] ), .A3(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[11] ), .A4(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[12] ), .ZN($abc$813$new_n95));
  NOR4_X1 $abc$813$blif$813$27 (.A1(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[2] ), .A2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[3] ), .A3(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[6] ), .A4(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[7] ), .ZN($abc$813$new_n96));
  NAND3_X1 $abc$813$blif$813$28 (.A1($abc$813$new_n94), .A2($abc$813$new_n95), .A3($abc$813$new_n96), .ZN($abc$813$new_n97));
  OAI22_X1 $abc$813$blif$813$29 (.A1($abc$813$new_n87), .A2($abc$813$new_n91), .B1($abc$813$new_n93), .B2($abc$813$new_n97), .ZN(tc));
  INV_X1 $abc$813$blif$813$3 (.A(up_down), .ZN($abc$813$new_n72));
  AND2_X1 $abc$813$blif$813$30 (.A1(\count[0] ), .A2(\count[1] ), .ZN($abc$813$new_n99));
  AND2_X1 $abc$813$blif$813$31 (.A1(\count[2] ), .A2($abc$813$new_n99), .ZN($abc$813$new_n100));
  AND2_X1 $abc$813$blif$813$32 (.A1(\count[3] ), .A2($abc$813$new_n100), .ZN($abc$813$new_n101));
  AND2_X1 $abc$813$blif$813$33 (.A1(\count[4] ), .A2($abc$813$new_n101), .ZN($abc$813$new_n102));
  AND3_X1 $abc$813$blif$813$34 (.A1(\count[6] ), .A2(\count[5] ), .A3($abc$813$new_n102), .ZN($abc$813$new_n103));
  AND2_X1 $abc$813$blif$813$35 (.A1(\count[7] ), .A2($abc$813$new_n103), .ZN($abc$813$new_n104));
  AND3_X1 $abc$813$blif$813$36 (.A1(\count[8] ), .A2(\count[9] ), .A3($abc$813$new_n104), .ZN($abc$813$new_n105));
  AND2_X1 $abc$813$blif$813$37 (.A1(\count[10] ), .A2($abc$813$new_n105), .ZN($abc$813$new_n106));
  AND2_X1 $abc$813$blif$813$38 (.A1(\count[11] ), .A2($abc$813$new_n106), .ZN($abc$813$new_n107));
  AND2_X1 $abc$813$blif$813$39 (.A1(\count[12] ), .A2($abc$813$new_n107), .ZN($abc$813$new_n108));
  INV_X1 $abc$813$blif$813$4 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[4] ), .ZN($abc$813$new_n73));
  AND2_X1 $abc$813$blif$813$40 (.A1(\count[13] ), .A2($abc$813$new_n108), .ZN($abc$813$new_n109));
  NAND2_X1 $abc$813$blif$813$41 (.A1(\count[14] ), .A2($abc$813$new_n109), .ZN($abc$813$new_n110));
  XOR2_X1 $abc$813$blif$813$42 (.A(\count[15] ), .B($abc$813$new_n110), .Z($abc$813$new_n111));
  AOI21_X1 $abc$813$blif$813$43 (.A(\count[1] ), .B1(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[1] ), .B2(\count[0] ), .ZN($abc$813$new_n112));
  OAI21_X1 $abc$813$blif$813$44 (.A($abc$813$new_n80), .B1($abc$813$new_n112), .B2($abc$813$new_n75), .ZN($abc$813$new_n113));
  AOI21_X1 $abc$813$blif$813$45 (.A(\count[3] ), .B1($abc$813$new_n113), .B2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[3] ), .ZN($abc$813$new_n114));
  OAI21_X1 $abc$813$blif$813$46 (.A($abc$813$new_n81), .B1($abc$813$new_n114), .B2($abc$813$new_n73), .ZN($abc$813$new_n115));
  AOI21_X1 $abc$813$blif$813$47 (.A(\count[5] ), .B1($abc$813$new_n115), .B2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[5] ), .ZN($abc$813$new_n116));
  OAI21_X1 $abc$813$blif$813$48 (.A($abc$813$new_n74), .B1($abc$813$new_n76), .B2($abc$813$new_n116), .ZN($abc$813$new_n117));
  AOI21_X1 $abc$813$blif$813$49 (.A(\count[7] ), .B1(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[7] ), .B2($abc$813$new_n117), .ZN($abc$813$new_n118));
  INV_X1 $abc$813$blif$813$5 (.A(\count[6] ), .ZN($abc$813$new_n74));
  OAI21_X1 $abc$813$blif$813$50 (.A($abc$813$new_n71), .B1($abc$813$new_n77), .B2($abc$813$new_n118), .ZN($abc$813$new_n119));
  AOI21_X1 $abc$813$blif$813$51 (.A(\count[9] ), .B1($abc$813$new_n119), .B2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[9] ), .ZN($abc$813$new_n120));
  OAI21_X1 $abc$813$blif$813$52 (.A($abc$813$new_n82), .B1($abc$813$new_n120), .B2($abc$813$new_n70), .ZN($abc$813$new_n121));
  AOI21_X1 $abc$813$blif$813$53 (.A(\count[11] ), .B1($abc$813$new_n121), .B2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[11] ), .ZN($abc$813$new_n122));
  OAI21_X1 $abc$813$blif$813$54 (.A($abc$813$new_n83), .B1($abc$813$new_n122), .B2($abc$813$new_n78), .ZN($abc$813$new_n123));
  AOI21_X1 $abc$813$blif$813$55 (.A(\count[13] ), .B1($abc$813$new_n123), .B2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[13] ), .ZN($abc$813$new_n124));
  OAI21_X1 $abc$813$blif$813$56 (.A($abc$813$new_n84), .B1($abc$813$new_n124), .B2($abc$813$new_n79), .ZN($abc$813$new_n125));
  XNOR2_X1 $abc$813$blif$813$57 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[15] ), .B($abc$813$new_n125), .ZN($abc$813$new_n126));
  MUX2_X1 $abc$813$blif$813$58 (.A($abc$813$new_n111), .B($abc$813$new_n126), .S($abc$813$new_n72), .Z($abc$813$new_n127));
  NOR2_X1 $abc$813$blif$813$59 (.A1($abc$813$new_n69), .A2(load), .ZN($abc$813$new_n128));
  INV_X1 $abc$813$blif$813$6 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[2] ), .ZN($abc$813$new_n75));
  INV_X1 $abc$813$blif$813$60 (.A($abc$813$new_n128), .ZN($abc$813$new_n129));
  NOR2_X1 $abc$813$blif$813$61 (.A1(en), .A2(load), .ZN($abc$813$new_n130));
  AOI22_X1 $abc$813$blif$813$62 (.A1(load), .A2(\data_in[15] ), .B1(\count[15] ), .B2($abc$813$new_n130), .ZN($abc$813$new_n131));
  OAI21_X1 $abc$813$blif$813$63 (.A($abc$813$new_n131), .B1($abc$813$new_n129), .B2($abc$813$new_n127), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$780 ));
  AOI222_X1 $abc$813$blif$813$64 (.A1(load), .A2(\data_in[0] ), .B1($abc$813$new_n128), .B2(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:19$add$3.$auto$alumacc.cc:578:replace_alu$72.P[0] ), .C1($abc$813$new_n130), .C2(\count[0] ), .ZN($abc$813$new_n133));
  INV_X1 $abc$813$blif$813$65 (.A($abc$813$new_n133), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$778 ));
  XOR2_X1 $abc$813$blif$813$66 (.A(\count[0] ), .B(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[1] ), .Z($abc$813$new_n135));
  NOR3_X1 $abc$813$blif$813$67 (.A1($abc$813$new_n72), .A2($abc$813$new_n85), .A3($abc$813$new_n99), .ZN($abc$813$new_n136));
  AOI21_X1 $abc$813$blif$813$68 (.A($abc$813$new_n136), .B1($abc$813$new_n135), .B2($abc$813$new_n72), .ZN($abc$813$new_n137));
  AOI22_X1 $abc$813$blif$813$69 (.A1(load), .A2(\data_in[1] ), .B1($abc$813$new_n130), .B2(\count[1] ), .ZN($abc$813$new_n138));
  INV_X1 $abc$813$blif$813$7 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[6] ), .ZN($abc$813$new_n76));
  OAI21_X1 $abc$813$blif$813$70 (.A($abc$813$new_n138), .B1($abc$813$new_n137), .B2($abc$813$new_n129), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$776 ));
  XNOR2_X1 $abc$813$blif$813$71 (.A($abc$813$new_n75), .B($abc$813$new_n112), .ZN($abc$813$new_n140));
  OAI21_X1 $abc$813$blif$813$72 (.A(up_down), .B1(\count[2] ), .B2($abc$813$new_n99), .ZN($abc$813$new_n141));
  OAI22_X1 $abc$813$blif$813$73 (.A1(up_down), .A2($abc$813$new_n140), .B1($abc$813$new_n141), .B2($abc$813$new_n100), .ZN($abc$813$new_n142));
  NAND2_X1 $abc$813$blif$813$74 (.A1(load), .A2(\data_in[2] ), .ZN($abc$813$new_n143));
  AOI22_X1 $abc$813$blif$813$75 (.A1(\count[2] ), .A2($abc$813$new_n130), .B1($abc$813$new_n142), .B2($abc$813$new_n128), .ZN($abc$813$new_n144));
  NAND2_X1 $abc$813$blif$813$76 (.A1($abc$813$new_n143), .A2($abc$813$new_n144), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$774 ));
  XOR2_X1 $abc$813$blif$813$77 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[3] ), .B($abc$813$new_n113), .Z($abc$813$new_n146));
  OAI21_X1 $abc$813$blif$813$78 (.A(up_down), .B1(\count[3] ), .B2($abc$813$new_n100), .ZN($abc$813$new_n147));
  NOR2_X1 $abc$813$blif$813$79 (.A1($abc$813$new_n101), .A2($abc$813$new_n147), .ZN($abc$813$new_n148));
  INV_X1 $abc$813$blif$813$8 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[8] ), .ZN($abc$813$new_n77));
  AOI21_X1 $abc$813$blif$813$80 (.A($abc$813$new_n148), .B1($abc$813$new_n146), .B2($abc$813$new_n72), .ZN($abc$813$new_n149));
  AOI22_X1 $abc$813$blif$813$81 (.A1(load), .A2(\data_in[3] ), .B1($abc$813$new_n130), .B2(\count[3] ), .ZN($abc$813$new_n150));
  OAI21_X1 $abc$813$blif$813$82 (.A($abc$813$new_n150), .B1($abc$813$new_n149), .B2($abc$813$new_n129), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$772 ));
  OAI21_X1 $abc$813$blif$813$83 (.A(up_down), .B1(\count[4] ), .B2($abc$813$new_n101), .ZN($abc$813$new_n152));
  NOR2_X1 $abc$813$blif$813$84 (.A1($abc$813$new_n102), .A2($abc$813$new_n152), .ZN($abc$813$new_n153));
  XNOR2_X1 $abc$813$blif$813$85 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[4] ), .B($abc$813$new_n114), .ZN($abc$813$new_n154));
  AOI21_X1 $abc$813$blif$813$86 (.A($abc$813$new_n153), .B1($abc$813$new_n154), .B2($abc$813$new_n72), .ZN($abc$813$new_n155));
  AOI22_X1 $abc$813$blif$813$87 (.A1(load), .A2(\data_in[4] ), .B1($abc$813$new_n130), .B2(\count[4] ), .ZN($abc$813$new_n156));
  OAI21_X1 $abc$813$blif$813$88 (.A($abc$813$new_n156), .B1($abc$813$new_n155), .B2($abc$813$new_n129), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$770 ));
  XOR2_X1 $abc$813$blif$813$89 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[5] ), .B($abc$813$new_n115), .Z($abc$813$new_n158));
  INV_X1 $abc$813$blif$813$9 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[12] ), .ZN($abc$813$new_n78));
  OAI21_X1 $abc$813$blif$813$90 (.A(up_down), .B1(\count[5] ), .B2($abc$813$new_n102), .ZN($abc$813$new_n159));
  AOI21_X1 $abc$813$blif$813$91 (.A($abc$813$new_n159), .B1($abc$813$new_n102), .B2(\count[5] ), .ZN($abc$813$new_n160));
  AOI21_X1 $abc$813$blif$813$92 (.A($abc$813$new_n160), .B1($abc$813$new_n158), .B2($abc$813$new_n72), .ZN($abc$813$new_n161));
  AOI22_X1 $abc$813$blif$813$93 (.A1(load), .A2(\data_in[5] ), .B1($abc$813$new_n130), .B2(\count[5] ), .ZN($abc$813$new_n162));
  OAI21_X1 $abc$813$blif$813$94 (.A($abc$813$new_n162), .B1($abc$813$new_n161), .B2($abc$813$new_n129), .ZN(\$abc$813$auto$rtlil.cc:3445:MuxGate$768 ));
  XNOR2_X1 $abc$813$blif$813$95 (.A(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[6] ), .B($abc$813$new_n116), .ZN($abc$813$new_n164));
  NOR2_X1 $abc$813$blif$813$96 (.A1(up_down), .A2($abc$813$new_n164), .ZN($abc$813$new_n165));
  AOI21_X1 $abc$813$blif$813$97 (.A(\count[6] ), .B1(\count[5] ), .B2($abc$813$new_n102), .ZN($abc$813$new_n166));
  OAI21_X1 $abc$813$blif$813$98 (.A(up_down), .B1($abc$813$new_n103), .B2($abc$813$new_n166), .ZN($abc$813$new_n167));
  NAND2_X1 $abc$813$blif$813$99 (.A1($abc$813$new_n128), .A2($abc$813$new_n167), .ZN($abc$813$new_n168));
  DFFR_X1 \$auto$ff.cc:337:slice$188  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$778 ), .Q(\count[0] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:19$add$3.$auto$alumacc.cc:578:replace_alu$72.P[0] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$189  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$776 ), .Q(\count[1] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[1] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$190  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$774 ), .Q(\count[2] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[2] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$191  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$772 ), .Q(\count[3] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[3] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$192  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$770 ), .Q(\count[4] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[4] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$193  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$768 ), .Q(\count[5] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[5] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$194  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$766 ), .Q(\count[6] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[6] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$195  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$764 ), .Q(\count[7] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[7] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$196  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$762 ), .Q(\count[8] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[8] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$197  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$760 ), .Q(\count[9] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[9] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$198  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$758 ), .Q(\count[10] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[10] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$199  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$756 ), .Q(\count[11] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[11] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$200  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$754 ), .Q(\count[12] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[12] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$201  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$752 ), .Q(\count[13] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[13] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$202  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$750 ), .Q(\count[14] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[14] ), .RN(rst_n));
  DFFR_X1 \$auto$ff.cc:337:slice$203  (.CK(clk), .D(\$abc$813$auto$rtlil.cc:3445:MuxGate$780 ), .Q(\count[15] ), .QN(\$techmap$C:/GPT_6,3/13_EDA_Studio/examples/rtl/counter.v:21$sub$4.$auto$alumacc.cc:578:replace_alu$75.P[15] ), .RN(rst_n));
  CLKBUF_X1 cts_buf_0 ();
  CLKBUF_X1 cts_buf_1 ();
  CLKBUF_X1 cts_buf_2 ();
  CLKBUF_X1 cts_buf_3 ();
  CLKBUF_X1 cts_buf_4 ();
  CLKBUF_X1 cts_buf_5 ();
  CLKBUF_X1 cts_buf_6 ();

endmodule
