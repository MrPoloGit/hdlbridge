use work.pkg_const_pkg.all;

entity pkg_const is
    port (
        a   : in  std_logic_vector(WIDTH - 1 downto 0);
        sum : out std_logic_vector(WIDTH - 1 downto 0)
    );
end entity pkg_const;

architecture rtl of pkg_const is
begin
    sum <= std_logic_vector(unsigned(a) + OFFSET);
end architecture rtl;
