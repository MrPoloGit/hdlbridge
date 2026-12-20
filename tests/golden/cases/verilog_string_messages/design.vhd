library ieee;
use ieee.std_logic_1164.all;

entity msg is
  generic (W : integer := 4; EN : boolean := true);
  port (a : in std_logic; y : out std_logic);
end entity;

architecture rtl of msg is
  -- only chooses among literals and its arguments: the text is kept
  function sel(c : boolean; t, f : string) return string is
  begin
    if c then
      return t;
    else
      return f;
    end if;
  end function;
  function size(n : integer) return string is
  begin
    if n > 8 then
      return "big";
    elsif n > 2 then
      return "wide";
    end if;
    return sel(EN, "narrow", "");
  end function;
  -- builds its text in a variable: Verilog output leaves it out
  function joined(n : integer) return string is
    variable v : string(1 to 2) := "ab";
  begin
    return v;
  end function;
begin
  assert W = 0 report "size " & size(W) & ", " & sel(W > 2, sel(EN, "on", "off"), "") &
    " and " & joined(W) & " end" severity note;
  y <= a;
end architecture;
