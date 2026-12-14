package flags is
  constant sim_c : boolean := false;
end package;
use work.flags.all;
entity e is
  generic (EN : boolean := true);
  port (a : in bit; y : out bit);
end e;
architecture rtl of e is
begin
  off: if not (EN or (EN and sim_c)) generate
    y <= a;
  end generate;
end rtl;
