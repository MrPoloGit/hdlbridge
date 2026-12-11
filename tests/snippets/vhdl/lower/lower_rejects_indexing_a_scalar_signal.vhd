entity e is
  port (y : out std_logic);
end e;
architecture rtl of e is
  signal plain : std_logic;
begin
  plain(0) <= '1';
end rtl;
