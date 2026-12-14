library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity e is
  port (d : in std_logic_vector(15 downto 0); y : out std_logic_vector(3 downto 0);
        b, c : out std_logic; w : out signed(7 downto 0));
end e;

architecture rtl of e is
  type bus_t is record
    addr : std_logic_vector(15 downto 0);
    data : signed(7 downto 0);
  end record;
  type mem_t is array (0 to 1) of std_logic_vector(7 downto 0);
  signal req : bus_t;
  signal mem : mem_t;
begin
  b <= req.addr(2);
  y <= req.addr(11 downto 8);
  w <= resize(req.data(5 downto 2), 8);
  c <= mem(0)(6);
end rtl;
