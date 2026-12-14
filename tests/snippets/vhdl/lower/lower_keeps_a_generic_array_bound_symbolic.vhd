entity e is
  generic (DEPTH : integer := 4);
end e;
architecture rtl of e is
  type mem_t is array (0 to DEPTH - 1) of std_logic;
  signal mem : mem_t;
begin
end rtl;
