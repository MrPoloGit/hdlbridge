entity rot_right is
    port (
        a : in  std_logic_vector(7 downto 0);
        y : out std_logic_vector(7 downto 0)
    );
end rot_right;

architecture rtl of rot_right is
begin
    y <= std_logic_vector(rotate_right(unsigned(a), 3));
end rtl;
