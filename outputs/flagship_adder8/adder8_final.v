// Exported by EDA STUDIO
module adder8 (
  \a[0] ,
  \a[1] ,
  \a[2] ,
  \a[3] ,
  \a[4] ,
  \a[5] ,
  \a[6] ,
  \a[7] ,
  \b[0] ,
  \b[1] ,
  \b[2] ,
  \b[3] ,
  \b[4] ,
  \b[5] ,
  \b[6] ,
  \b[7] ,
  cin,
  cout,
  \sum[0] ,
  \sum[1] ,
  \sum[2] ,
  \sum[3] ,
  \sum[4] ,
  \sum[5] ,
  \sum[6] ,
  \sum[7] 
);

  input \a[0] ;
  input \a[1] ;
  input \a[2] ;
  input \a[3] ;
  input \a[4] ;
  input \a[5] ;
  input \a[6] ;
  input \a[7] ;
  input \b[0] ;
  input \b[1] ;
  input \b[2] ;
  input \b[3] ;
  input \b[4] ;
  input \b[5] ;
  input \b[6] ;
  input \b[7] ;
  input cin;
  output cout;
  output \sum[0] ;
  output \sum[1] ;
  output \sum[2] ;
  output \sum[3] ;
  output \sum[4] ;
  output \sum[5] ;
  output \sum[6] ;
  output \sum[7] ;

  wire $abc$140$new_n27;
  wire $abc$140$new_n28;
  wire $abc$140$new_n37;
  wire $abc$140$new_n38;
  wire $abc$140$new_n39;
  wire $abc$140$new_n40;
  wire $abc$140$new_n41;
  wire $abc$140$new_n42;
  wire $abc$140$new_n43;
  wire $abc$140$new_n44;
  wire $abc$140$new_n45;
  wire $abc$140$new_n46;
  wire $abc$140$new_n29;
  wire $abc$140$new_n36;
  wire $abc$140$new_n47;
  wire $abc$140$new_n33;
  wire $abc$140$new_n34;
  wire $abc$140$new_n48;
  wire $abc$140$new_n49;
  wire $abc$140$new_n50;
  wire $abc$140$new_n32;
  wire $abc$140$new_n51;
  wire $abc$140$new_n52;
  wire $abc$140$new_n53;
  wire $abc$140$new_n31;
  wire $abc$140$new_n54;
  wire $abc$140$new_n30;
  wire $abc$140$new_n55;
  wire $abc$140$new_n56;
  wire $abc$140$new_n58;
  wire $abc$140$new_n35;

  NOR2_X1 $abc$140$blif$140$0 (.A1(\a[7] ), .A2(\b[7] ), .ZN($abc$140$new_n27));
  NAND2_X1 $abc$140$blif$140$1 (.A1(\a[7] ), .A2(\b[7] ), .ZN($abc$140$new_n28));
  NAND2_X1 $abc$140$blif$140$10 (.A1(\a[1] ), .A2(\b[1] ), .ZN($abc$140$new_n37));
  AND2_X1 $abc$140$blif$140$11 (.A1(\a[0] ), .A2(\b[0] ), .ZN($abc$140$new_n38));
  OR2_X1 $abc$140$blif$140$12 (.A1(\a[0] ), .A2(\b[0] ), .ZN($abc$140$new_n39));
  XNOR2_X1 $abc$140$blif$140$13 (.A(\a[0] ), .B(\b[0] ), .ZN($abc$140$new_n40));
  AOI21_X1 $abc$140$blif$140$14 (.A($abc$140$new_n38), .B1($abc$140$new_n39), .B2(cin), .ZN($abc$140$new_n41));
  NOR2_X1 $abc$140$blif$140$15 (.A1(\a[1] ), .A2(\b[1] ), .ZN($abc$140$new_n42));
  XOR2_X1 $abc$140$blif$140$16 (.A(\a[1] ), .B(\b[1] ), .Z($abc$140$new_n43));
  OAI21_X1 $abc$140$blif$140$17 (.A($abc$140$new_n37), .B1($abc$140$new_n41), .B2($abc$140$new_n42), .ZN($abc$140$new_n44));
  OR2_X1 $abc$140$blif$140$18 (.A1(\a[2] ), .A2(\b[2] ), .ZN($abc$140$new_n45));
  XNOR2_X1 $abc$140$blif$140$19 (.A(\a[2] ), .B(\b[2] ), .ZN($abc$140$new_n46));
  OR2_X1 $abc$140$blif$140$2 (.A1(\a[6] ), .A2(\b[6] ), .ZN($abc$140$new_n29));
  AOI21_X1 $abc$140$blif$140$20 (.A($abc$140$new_n36), .B1($abc$140$new_n44), .B2($abc$140$new_n45), .ZN($abc$140$new_n47));
  OAI21_X1 $abc$140$blif$140$21 (.A($abc$140$new_n33), .B1($abc$140$new_n34), .B2($abc$140$new_n47), .ZN($abc$140$new_n48));
  OR2_X1 $abc$140$blif$140$22 (.A1(\a[4] ), .A2(\b[4] ), .ZN($abc$140$new_n49));
  XNOR2_X1 $abc$140$blif$140$23 (.A(\a[4] ), .B(\b[4] ), .ZN($abc$140$new_n50));
  AOI21_X1 $abc$140$blif$140$24 (.A($abc$140$new_n32), .B1($abc$140$new_n48), .B2($abc$140$new_n49), .ZN($abc$140$new_n51));
  NOR2_X1 $abc$140$blif$140$25 (.A1(\a[5] ), .A2(\b[5] ), .ZN($abc$140$new_n52));
  XOR2_X1 $abc$140$blif$140$26 (.A(\a[5] ), .B(\b[5] ), .Z($abc$140$new_n53));
  OAI21_X1 $abc$140$blif$140$27 (.A($abc$140$new_n31), .B1($abc$140$new_n51), .B2($abc$140$new_n52), .ZN($abc$140$new_n54));
  AOI21_X1 $abc$140$blif$140$28 (.A($abc$140$new_n30), .B1($abc$140$new_n54), .B2($abc$140$new_n29), .ZN($abc$140$new_n55));
  XNOR2_X1 $abc$140$blif$140$29 (.A(\a[6] ), .B(\b[6] ), .ZN($abc$140$new_n56));
  AND2_X1 $abc$140$blif$140$3 (.A1(\a[6] ), .A2(\b[6] ), .ZN($abc$140$new_n30));
  OAI21_X1 $abc$140$blif$140$30 (.A($abc$140$new_n28), .B1($abc$140$new_n55), .B2($abc$140$new_n27), .ZN(cout));
  XOR2_X1 $abc$140$blif$140$31 (.A(\a[7] ), .B(\b[7] ), .Z($abc$140$new_n58));
  XNOR2_X1 $abc$140$blif$140$32 (.A($abc$140$new_n55), .B($abc$140$new_n58), .ZN(\sum[7] ));
  XNOR2_X1 $abc$140$blif$140$33 (.A(cin), .B($abc$140$new_n40), .ZN(\sum[0] ));
  XNOR2_X1 $abc$140$blif$140$34 (.A($abc$140$new_n41), .B($abc$140$new_n43), .ZN(\sum[1] ));
  XNOR2_X1 $abc$140$blif$140$35 (.A($abc$140$new_n44), .B($abc$140$new_n46), .ZN(\sum[2] ));
  XNOR2_X1 $abc$140$blif$140$36 (.A($abc$140$new_n35), .B($abc$140$new_n47), .ZN(\sum[3] ));
  XNOR2_X1 $abc$140$blif$140$37 (.A($abc$140$new_n48), .B($abc$140$new_n50), .ZN(\sum[4] ));
  XNOR2_X1 $abc$140$blif$140$38 (.A($abc$140$new_n51), .B($abc$140$new_n53), .ZN(\sum[5] ));
  XNOR2_X1 $abc$140$blif$140$39 (.A($abc$140$new_n54), .B($abc$140$new_n56), .ZN(\sum[6] ));
  NAND2_X1 $abc$140$blif$140$4 (.A1(\a[5] ), .A2(\b[5] ), .ZN($abc$140$new_n31));
  AND2_X1 $abc$140$blif$140$5 (.A1(\a[4] ), .A2(\b[4] ), .ZN($abc$140$new_n32));
  NAND2_X1 $abc$140$blif$140$6 (.A1(\a[3] ), .A2(\b[3] ), .ZN($abc$140$new_n33));
  NOR2_X1 $abc$140$blif$140$7 (.A1(\a[3] ), .A2(\b[3] ), .ZN($abc$140$new_n34));
  XOR2_X1 $abc$140$blif$140$8 (.A(\a[3] ), .B(\b[3] ), .Z($abc$140$new_n35));
  AND2_X1 $abc$140$blif$140$9 (.A1(\a[2] ), .A2(\b[2] ), .ZN($abc$140$new_n36));

endmodule
